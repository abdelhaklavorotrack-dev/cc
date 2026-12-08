#include "vulkan_device_internal.hpp"

namespace nova::rhi::vk_detail {

// ---------------------------------------------------------------- init / teardown

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanDevice::debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                                            VkDebugUtilsMessageTypeFlagsEXT,
                                                            const VkDebugUtilsMessengerCallbackDataEXT* data,
                                                            void* user) {
    auto* self = static_cast<VulkanDevice*>(user);
    if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        self->validation_errors_.fetch_add(1);
        NOVA_ERROR("Vulkan", "{}", data->pMessage);
    } else if (severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        NOVA_WARN("Vulkan", "{}", data->pMessage);
    }
    return VK_FALSE;
}

bool VulkanDevice::init() {
    if (volkInitialize() != VK_SUCCESS) {
        NOVA_ERROR("RHI", "Vulkan loader not found");
        return false;
    }
    const u32 inst_ver = volkGetInstanceVersion();
    if (inst_ver < VK_API_VERSION_1_1) {
        NOVA_ERROR("RHI", "Vulkan 1.1+ instance required (found {})", version_string(inst_ver));
        return false;
    }
    if (!create_instance() || !pick_physical_device() || !create_device() || !create_frames()) {
        return false;
    }
    shaders_.reserve(512);
    pipelines_.reserve(512);
    init_pipeline_cache();
    init_dlss();
    if (!(surface_ ? create_swapchain() : (create_offscreen_target() && create_depth()))) {
        return false;
    }
    NOVA_INFO("RHI", "Vulkan {} on {}{} | {}x{} | validation {} | gpu timing {} | ray tracing {} | DLSS {}",
              info_.api_version, info_.device_name, info_.software ? " (software)" : "", extent_.width, extent_.height,
              info_.validation ? "on" : "off", info_.gpu_timing ? "on" : "off", info_.ray_tracing ? "on" : "off",
              info_.dlss ? "on" : "off");
    return true;
}

bool VulkanDevice::create_instance() {
    std::vector<const char*> extensions;
    if (desc_.window) {
        extensions = platform::vulkan_instance_extensions(*desc_.window);
        if (extensions.empty()) {
            NOVA_ERROR("RHI", "window cannot present with Vulkan");
            return false;
        }
    }

    std::vector<std::string> owned_exts;
#if defined(NOVA_HAS_DLSS)
    {
        const wchar_t* dll_paths[] = {NOVA_DLSS_DLL_DIR};
        NVSDK_NGX_FeatureCommonInfo common_info{};
        common_info.PathListInfo.Path = dll_paths;
        common_info.PathListInfo.Length = 1;
        NVSDK_NGX_FeatureDiscoveryInfo disc{};
        disc.SDKVersion = NVSDK_NGX_Version_API;
        disc.FeatureID = NVSDK_NGX_Feature_SuperSampling;
        disc.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
        disc.Identifier.v.ProjectDesc.ProjectId = "a0f57b54-1daf-4934-90ae-c4035c19df04";
        disc.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
        disc.Identifier.v.ProjectDesc.EngineVersion = "1.0";
        disc.ApplicationDataPath = L".";
        disc.FeatureInfo = &common_info;

        u32 ngx_ext_count = 0;
        VkExtensionProperties* ngx_exts = nullptr;
        if (NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&disc, &ngx_ext_count, &ngx_exts))) {
            u32 avail_count = 0;
            vkEnumerateInstanceExtensionProperties(nullptr, &avail_count, nullptr);
            std::vector<VkExtensionProperties> avail(avail_count);
            vkEnumerateInstanceExtensionProperties(nullptr, &avail_count, avail.data());
            for (u32 i = 0; i < ngx_ext_count; ++i) {
                const char* name = ngx_exts[i].extensionName;
                const bool supported = std::ranges::any_of(avail, [&](const VkExtensionProperties& e) {
                    return std::strcmp(e.extensionName, name) == 0;
                });
                const bool already = std::ranges::any_of(extensions, [&](const char* e) {
                    return std::strcmp(e, name) == 0;
                });
                if (supported && !already) {
                    owned_exts.emplace_back(name);
                }
            }
            for (const std::string& s : owned_exts) {
                extensions.push_back(s.c_str());
            }
        }
    }
#endif

    std::vector<const char*> layers;
    if (desc_.validation) {
        u32 count = 0;
        vkEnumerateInstanceLayerProperties(&count, nullptr);
        std::vector<VkLayerProperties> props(count);
        vkEnumerateInstanceLayerProperties(&count, props.data());
        const bool found = std::ranges::any_of(
            props, [](const VkLayerProperties& p) { return std::strcmp(p.layerName, kValidationLayer) == 0; });
        if (found) {
            layers.push_back(kValidationLayer);
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            info_.validation = true;
        } else {
            NOVA_WARN("RHI", "validation requested but {} is not installed", kValidationLayer);
        }
    }

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "NOVA";
    app.pEngineName = "NOVA Engine";
    app.engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    app.apiVersion = std::min(volkGetInstanceVersion(), VK_API_VERSION_1_3);

    VkDebugUtilsMessengerCreateInfoEXT dbg{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    dbg.pfnUserCallback = &debug_callback;
    dbg.pUserData = this;

    // macOS MoltenVK / Vulkan Portability Enumeration (required to discover Apple Metal GPUs via MoltenVK!)
    bool portability_enum = false;
    {
        u32 inst_ext_count = 0;
        vkEnumerateInstanceExtensionProperties(nullptr, &inst_ext_count, nullptr);
        std::vector<VkExtensionProperties> inst_exts(inst_ext_count);
        vkEnumerateInstanceExtensionProperties(nullptr, &inst_ext_count, inst_exts.data());
        for (const auto& e : inst_exts) {
            if (std::strcmp(e.extensionName, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0) {
                if (std::ranges::none_of(extensions, [](const char* s) {
                        return std::strcmp(s, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) == 0;
                    })) {
                    extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
                }
                portability_enum = true;
                break;
            }
        }
    }

    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pNext = info_.validation ? &dbg : nullptr; // also covers instance creation/destruction
    ci.flags = portability_enum ? VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR : 0;
    ci.pApplicationInfo = &app;
    ci.enabledLayerCount = static_cast<u32>(layers.size());
    ci.ppEnabledLayerNames = layers.data();
    ci.enabledExtensionCount = static_cast<u32>(extensions.size());
    ci.ppEnabledExtensionNames = extensions.data();
    if (!vk_ok(vkCreateInstance(&ci, nullptr, &instance_), "vkCreateInstance")) {
        return false;
    }
    volkLoadInstanceOnly(instance_);

    if (info_.validation &&
        !vk_ok(vkCreateDebugUtilsMessengerEXT(instance_, &dbg, nullptr, &messenger_), "debug messenger")) {
        return false;
    }
    if (desc_.window) {
        surface_ = reinterpret_cast<VkSurfaceKHR>(platform::create_vulkan_surface(*desc_.window, instance_));
        if (!surface_) {
            return false;
        }
    }
    return true;
}

bool VulkanDevice::pick_physical_device() {
    u32 count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(instance_, &count, devices.data());

    int best_score = -1;
    for (VkPhysicalDevice pd : devices) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(pd, &props);
        if (props.apiVersion < VK_API_VERSION_1_1) {
            continue;
        }
        const bool api12 = (props.apiVersion >= VK_API_VERSION_1_2);
        const bool api13 = (props.apiVersion >= VK_API_VERSION_1_3);
        VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
        VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, api13 ? &f13 : nullptr};
        VkPhysicalDeviceShaderDrawParametersFeatures f_sdp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES};
        // VkPhysicalDeviceVulkan11Features was added in Vulkan 1.2; Vulkan 1.1 drivers (e.g. legacy GT 740 Kepler)
        // only recognize VkPhysicalDeviceShaderDrawParametersFeatures.
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                       api12 ? static_cast<void*>(&f11) : static_cast<void*>(&f_sdp)};
        vkGetPhysicalDeviceFeatures2(pd, &f2);
        // shaderDrawParameters: SV_VertexID in Slang-generated SPIR-V (fullscreen passes).
        const bool has_sdp = api12 ? (f11.shaderDrawParameters != VK_FALSE) : (f_sdp.shaderDrawParameters != VK_FALSE);
        if (!has_sdp) {
            continue;
        }
        const bool force_legacy = (std::getenv("NOVA_LEGACY_VK") != nullptr);
        const bool has_dyn = !force_legacy && api13 && (f13.dynamicRendering != VK_FALSE);
        const bool has_s2  = !force_legacy && api13 && (f13.synchronization2 != VK_FALSE);
        if (surface_) {
            u32 ext_count = 0;
            vkEnumerateDeviceExtensionProperties(pd, nullptr, &ext_count, nullptr);
            std::vector<VkExtensionProperties> exts(ext_count);
            vkEnumerateDeviceExtensionProperties(pd, nullptr, &ext_count, exts.data());
            if (std::ranges::none_of(exts, [](const VkExtensionProperties& e) {
                    return std::strcmp(e.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0;
                })) {
                continue;
            }
        }

        u32 qcount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, nullptr);
        std::vector<VkQueueFamilyProperties> qprops(qcount);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, qprops.data());
        std::optional<u32> family;
        for (u32 i = 0; i < qcount; ++i) {
            VkBool32 present = VK_TRUE;
            if (surface_) {
                vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, surface_, &present);
            }
            if ((qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) {
                family = i;
                break;
            }
        }
        if (!family) {
            continue;
        }

        int score = 0;
        switch (props.deviceType) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: score = 3; break;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: score = 2; break;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: score = 1; break;
        default: score = 0; break;
        }
        // Discrete NVIDIA first on multi-GPU (Optimus) machines; NOVA_GPU=<name substring> overrides.
        score = score * 10 + (props.vendorID == 0x10DE ? 1 : 0);
        if (const char* wanted = std::getenv("NOVA_GPU");
            wanted && *wanted && std::string_view(props.deviceName).find(wanted) != std::string_view::npos) {
            score += 1000;
        }
        if (score > best_score) {
            best_score = score;
            physical_ = pd;
            queue_family_ = *family;
            info_.device_name = props.deviceName;
            info_.api_version = version_string(props.apiVersion);
            info_.software = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
            timestamp_period_ns_ = props.limits.timestampPeriod;
            max_anisotropy_ = f2.features.samplerAnisotropy ? std::min(16.0f, props.limits.maxSamplerAnisotropy) : 0.0f;
            multi_draw_indirect_ = f2.features.multiDrawIndirect != VK_FALSE;
            fill_mode_non_solid_ = f2.features.fillModeNonSolid != VK_FALSE;
            texture_compression_bc_ = (f2.features.textureCompressionBC != VK_FALSE) && !info_.software;
            fragment_stores_and_atomics_ = f2.features.fragmentStoresAndAtomics != VK_FALSE;
            const u32 bits = qprops[*family].timestampValidBits;
            timestamp_mask_ = bits >= 64 ? ~0ull : ((1ull << bits) - 1);
            info_.gpu_timing = bits > 0 && props.limits.timestampPeriod > 0;
            selected_api_version_ = props.apiVersion;
            use_dynamic_rendering_ = has_dyn;
            use_sync2_ = has_s2;
        }
    }
    if (!physical_) {
        NOVA_ERROR("RHI", "no GPU with Vulkan 1.1+ and shaderDrawParameters{}",
                   surface_ ? " that can present to the window" : "");
        return false;
    }
    info_.backend = "Vulkan";
    vkGetPhysicalDeviceMemoryProperties(physical_, &mem_props_);
    device_local_vram_bytes_ = 0;
    for (u32 i = 0; i < mem_props_.memoryHeapCount; ++i) {
        if ((mem_props_.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u) {
            device_local_vram_bytes_ = std::max<u64>(device_local_vram_bytes_, mem_props_.memoryHeaps[i].size);
        }
    }
    low_vram_ = !use_dynamic_rendering_ || info_.software ||
                (device_local_vram_bytes_ > 0 && device_local_vram_bytes_ <= (2600ull << 20));
    mem_pool_.set_low_vram(low_vram_);
    if (low_vram_) {
        NOVA_INFO("RHI", "Low-VRAM / Legacy GPU profile active ({:.0f} MB VRAM): 16 MB slabs, 16 MB staging, max 1024px textures",
                  static_cast<f64>(device_local_vram_bytes_) / (1024.0 * 1024.0));
    }
    return true;
}

bool VulkanDevice::ray_tracing_supported() const {
    if (!desc_.ray_tracing) {
        return false;
    }
    if (const char* off = std::getenv("NOVA_NO_RT"); off && *off && *off != '0') {
        return false;
    }
    u32 ext_count = 0;
    vkEnumerateDeviceExtensionProperties(physical_, nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> exts(ext_count);
    vkEnumerateDeviceExtensionProperties(physical_, nullptr, &ext_count, exts.data());
    for (const char* needed : {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME, VK_KHR_RAY_QUERY_EXTENSION_NAME,
                               VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME}) {
        if (std::ranges::none_of(exts, [&](const VkExtensionProperties& e) {
                return std::strcmp(e.extensionName, needed) == 0;
            })) {
            return false;
        }
    }
    VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rq};
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &as};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12};
    vkGetPhysicalDeviceFeatures2(physical_, &f2);
    return as.accelerationStructure && rq.rayQuery && f12.bufferDeviceAddress;
}

bool VulkanDevice::mesh_shaders_supported() const {
    if (const char* off = std::getenv("NOVA_NO_MESH_SHADERS"); off && *off && *off != '0') {
        return false;
    }
    if (selected_api_version_ < VK_API_VERSION_1_2) {
        return false;
    }
    u32 ext_count = 0;
    vkEnumerateDeviceExtensionProperties(physical_, nullptr, &ext_count, nullptr);
    std::vector<VkExtensionProperties> exts(ext_count);
    vkEnumerateDeviceExtensionProperties(physical_, nullptr, &ext_count, exts.data());
    const bool has_ext = std::ranges::any_of(exts, [](const VkExtensionProperties& e) {
        return std::strcmp(e.extensionName, VK_EXT_MESH_SHADER_EXTENSION_NAME) == 0;
    });
    if (!has_ext) {
        return false;
    }
    VkPhysicalDeviceMeshShaderFeaturesEXT msf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &msf};
    vkGetPhysicalDeviceFeatures2(physical_, &f2);
    return msf.taskShader && msf.meshShader;
}

bool VulkanDevice::create_device() {
    const f32 priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = queue_family_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;

    const bool rt = ray_tracing_supported();
    const bool ms = mesh_shaders_supported();
    VkPhysicalDeviceMeshShaderFeaturesEXT msf{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT};
    msf.taskShader = VK_TRUE;
    msf.meshShader = VK_TRUE;
    VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
                                           ms ? static_cast<void*>(&msf) : nullptr};
    rq.rayQuery = VK_TRUE;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR, &rq};
    as.accelerationStructure = VK_TRUE;
    bool int64_atomics_ok = false;
    bool bindless_ok = false;
    if (selected_api_version_ >= VK_API_VERSION_1_2) {
        VkPhysicalDeviceVulkan12Features q12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        VkPhysicalDeviceFeatures2 qf2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &q12};
        vkGetPhysicalDeviceFeatures2(physical_, &qf2);
        int64_atomics_ok = (qf2.features.shaderInt64 == VK_TRUE) && (q12.shaderBufferInt64Atomics == VK_TRUE);
        bindless_ok = (q12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE) &&
                      (q12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE) &&
                      (q12.descriptorBindingPartiallyBound == VK_TRUE) &&
                      (q12.runtimeDescriptorArray == VK_TRUE);
    }
    void* f12_next = rt ? static_cast<void*>(&as) : (ms ? static_cast<void*>(&msf) : nullptr);
    VkPhysicalDeviceVulkan12Features f12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, f12_next};
    f12.bufferDeviceAddress = rt ? VK_TRUE : VK_FALSE;
    f12.shaderBufferInt64Atomics = int64_atomics_ok ? VK_TRUE : VK_FALSE;
    f12.shaderSampledImageArrayNonUniformIndexing = bindless_ok ? VK_TRUE : VK_FALSE;
    f12.descriptorBindingSampledImageUpdateAfterBind = bindless_ok ? VK_TRUE : VK_FALSE;
    f12.descriptorBindingPartiallyBound = bindless_ok ? VK_TRUE : VK_FALSE;
    f12.runtimeDescriptorArray = bindless_ok ? VK_TRUE : VK_FALSE;
    info_.bindless_textures = bindless_ok;

    VkPhysicalDeviceVulkan13Features f13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                         (selected_api_version_ >= VK_API_VERSION_1_2) ? static_cast<void*>(&f12) : nullptr};
    f13.dynamicRendering = use_dynamic_rendering_ ? VK_TRUE : VK_FALSE;
    f13.synchronization2 = use_sync2_ ? VK_TRUE : VK_FALSE;
    void* f11_next = (selected_api_version_ >= VK_API_VERSION_1_3)
                         ? static_cast<void*>(&f13)
                         : ((selected_api_version_ >= VK_API_VERSION_1_2 && rt) ? static_cast<void*>(&f12) : nullptr);
    VkPhysicalDeviceVulkan11Features f11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, f11_next};
    f11.shaderDrawParameters = VK_TRUE;
    VkPhysicalDeviceShaderDrawParametersFeatures f_sdp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES};
    f_sdp.shaderDrawParameters = VK_TRUE;
    g_vk_use_sync2 = use_sync2_;
    if (!use_dynamic_rendering_ || !use_sync2_) {
        NOVA_INFO("RHI", "Legacy Vulkan {} compatibility mode active (RenderPass + Sync1 fallback for {})",
                  info_.api_version, info_.device_name);
    }

    VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                                   (selected_api_version_ >= VK_API_VERSION_1_2) ? static_cast<void*>(&f11)
                                                                                 : static_cast<void*>(&f_sdp)};
    f2.features.samplerAnisotropy = max_anisotropy_ > 0.0f ? VK_TRUE : VK_FALSE;
    f2.features.multiDrawIndirect = multi_draw_indirect_ ? VK_TRUE : VK_FALSE;
    f2.features.fillModeNonSolid = fill_mode_non_solid_ ? VK_TRUE : VK_FALSE;
    f2.features.textureCompressionBC = texture_compression_bc_ ? VK_TRUE : VK_FALSE;
    f2.features.fragmentStoresAndAtomics = fragment_stores_and_atomics_ ? VK_TRUE : VK_FALSE;
    f2.features.shaderInt64 = int64_atomics_ok ? VK_TRUE : VK_FALSE;

    std::vector<const char*> extensions;
    if (surface_) {
        extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }
    if (rt) {
        extensions.push_back(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
        extensions.push_back(VK_KHR_RAY_QUERY_EXTENSION_NAME);
        extensions.push_back(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);
    }
    if (ms) {
        extensions.push_back(VK_EXT_MESH_SHADER_EXTENSION_NAME);
    }
    // macOS MoltenVK requires VK_KHR_portability_subset whenever the physical device exposes it.
    bool has_cluster_as = false;
    {
        u32 dev_ext_count = 0;
        vkEnumerateDeviceExtensionProperties(physical_, nullptr, &dev_ext_count, nullptr);
        std::vector<VkExtensionProperties> dev_exts(dev_ext_count);
        vkEnumerateDeviceExtensionProperties(physical_, nullptr, &dev_ext_count, dev_exts.data());
        for (const auto& e : dev_exts) {
            if (std::strcmp(e.extensionName, "VK_KHR_portability_subset") == 0) {
                extensions.push_back("VK_KHR_portability_subset");
            } else if (std::strcmp(e.extensionName, "VK_NV_cluster_acceleration_structure") == 0) {
                has_cluster_as = true;
            } else if (std::strcmp(e.extensionName, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0) {
                extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
                has_memory_budget_ = true;
            }
        }
    }
    std::vector<std::string> owned_dev_exts;
#if defined(NOVA_HAS_DLSS)
    {
        const wchar_t* dll_paths[] = {NOVA_DLSS_DLL_DIR};
        NVSDK_NGX_FeatureCommonInfo common_info{};
        common_info.PathListInfo.Path = dll_paths;
        common_info.PathListInfo.Length = 1;
        NVSDK_NGX_FeatureDiscoveryInfo disc{};
        disc.SDKVersion = NVSDK_NGX_Version_API;
        disc.FeatureID = NVSDK_NGX_Feature_SuperSampling;
        disc.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
        disc.Identifier.v.ProjectDesc.ProjectId = "a0f57b54-1daf-4934-90ae-c4035c19df04";
        disc.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
        disc.Identifier.v.ProjectDesc.EngineVersion = "1.0";
        disc.ApplicationDataPath = L".";
        disc.FeatureInfo = &common_info;

        u32 ngx_ext_count = 0;
        VkExtensionProperties* ngx_exts = nullptr;
        if (NVSDK_NGX_SUCCEED(NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance_, physical_, &disc,
                                                                                     &ngx_ext_count, &ngx_exts))) {
            u32 avail_count = 0;
            vkEnumerateDeviceExtensionProperties(physical_, nullptr, &avail_count, nullptr);
            std::vector<VkExtensionProperties> avail(avail_count);
            vkEnumerateDeviceExtensionProperties(physical_, nullptr, &avail_count, avail.data());
            for (u32 i = 0; i < ngx_ext_count; ++i) {
                const char* name = ngx_exts[i].extensionName;
                const bool supported = std::ranges::any_of(avail, [&](const VkExtensionProperties& e) {
                    return std::strcmp(e.extensionName, name) == 0;
                });
                const bool already = std::ranges::any_of(extensions, [&](const char* e) {
                    return std::strcmp(e, name) == 0;
                });
                if (supported && !already) {
                    owned_dev_exts.emplace_back(name);
                }
            }
            for (const std::string& s : owned_dev_exts) {
                extensions.push_back(s.c_str());
            }
        }
    }
#endif
    VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &f2};
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &qci;
    ci.enabledExtensionCount = static_cast<u32>(extensions.size());
    ci.ppEnabledExtensionNames = extensions.empty() ? nullptr : extensions.data();
    if (!vk_ok(vkCreateDevice(physical_, &ci, nullptr, &device_), "vkCreateDevice")) {
        return false;
    }
    volkLoadDevice(device_);
    vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
    info_.ray_tracing = rt;
    info_.mesh_shaders = ms && (vkCmdDrawMeshTasksEXT != nullptr);
    info_.int64_atomics = int64_atomics_ok;
    info_.cluster_acceleration_structure = has_cluster_as && rt;
    if (info_.mesh_shaders) {
        NOVA_INFO("RHI", "Hardware VK_EXT_mesh_shader ACTIVE (Task + Mesh Shaders ready on {})", info_.device_name);
    }
    if (info_.cluster_acceleration_structure) {
        NOVA_INFO("RHI", "RTX Mega Geometry (VK_NV_cluster_acceleration_structure) READY on {}", info_.device_name);
    }
    if (rt) {
        VkPhysicalDeviceAccelerationStructurePropertiesKHR asp{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &asp};
        vkGetPhysicalDeviceProperties2(physical_, &p2);
        scratch_alignment_ = std::max<VkDeviceSize>(asp.minAccelerationStructureScratchOffsetAlignment, 16);
    }
    return true;
}

bool VulkanDevice::create_frames() {
    for (Frame& f : frames_) {
        VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pci.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pci.queueFamilyIndex = queue_family_;
        if (!vk_ok(vkCreateCommandPool(device_, &pci, nullptr, &f.pool), "vkCreateCommandPool")) {
            return false;
        }
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (!vk_ok(vkAllocateCommandBuffers(device_, &ai, &f.cmd), "vkAllocateCommandBuffers") ||
            !vk_ok(vkCreateFence(device_, &fci, nullptr, &f.fence), "vkCreateFence") ||
            !vk_ok(vkCreateSemaphore(device_, &sci, nullptr, &f.image_available), "vkCreateSemaphore")) {
            return false;
        }
        VkDescriptorPool initial_pool = create_frame_descriptor_pool();
        if (!initial_pool) {
            return false;
        }
        f.descriptor_pools.push_back(initial_pool);
        f.active_pool_idx = 0;
    }
    for (Filter filter : {Filter::Linear, Filter::Nearest}) {
        const VkFilter vf = filter == Filter::Linear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = vf;
        sci.minFilter = vf;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        VkSampler& out = filter == Filter::Linear ? linear_sampler_ : nearest_sampler_;
        if (!vk_ok(vkCreateSampler(device_, &sci, nullptr, &out), "vkCreateSampler")) {
            return false;
        }
    }
    {
        VkSamplerCreateInfo sci{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sci.magFilter = VK_FILTER_LINEAR;
        sci.minFilter = VK_FILTER_LINEAR;
        sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        sci.anisotropyEnable = max_anisotropy_ > 0.0f ? VK_TRUE : VK_FALSE;
        // 16x hardware anisotropic filtering + neutral 0.0 mip bias: razor-sharp 4K textures with ZERO crunchy normal-map aliasing!
        sci.maxAnisotropy = std::clamp(max_anisotropy_, 1.0f, 16.0f);
        sci.mipLodBias = 0.0f;
        sci.maxLod = VK_LOD_CLAMP_NONE;
        if (!vk_ok(vkCreateSampler(device_, &sci, nullptr, &material_sampler_), "vkCreateSampler")) {
            return false;
        }
    }
    if (info_.bindless_textures) {
        if (!init_bindless()) {
            info_.bindless_textures = false;
        }
    }
    if (info_.gpu_timing) {
        VkQueryPoolCreateInfo qci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qci.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qci.queryCount = kQueriesPerFrame * kFramesInFlight;
        if (!vk_ok(vkCreateQueryPool(device_, &qci, nullptr, &query_pool_), "vkCreateQueryPool")) {
            info_.gpu_timing = false;
        }
    }
    return true;
}

bool VulkanDevice::init_bindless() {
    VkDescriptorBindingFlags bflags =
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
    VkDescriptorSetLayoutBindingFlagsCreateInfo bfci{
        VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};
    bfci.bindingCount = 1;
    bfci.pBindingFlags = &bflags;

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = kBindlessTextureCap;
    binding.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, &bfci};
    dsl.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
    dsl.bindingCount = 1;
    dsl.pBindings = &binding;
    if (!vk_ok(vkCreateDescriptorSetLayout(device_, &dsl, nullptr, &bindless_set_layout_), "bindless set layout")) {
        return false;
    }

    VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kBindlessTextureCap * kFramesInFlight};
    VkDescriptorPoolCreateInfo dpci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpci.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
    dpci.maxSets = kFramesInFlight;
    dpci.poolSizeCount = 1;
    dpci.pPoolSizes = &pool_size;
    if (!vk_ok(vkCreateDescriptorPool(device_, &dpci, nullptr, &bindless_pool_), "bindless desc pool")) {
        shutdown_bindless();
        return false;
    }

    std::array<VkDescriptorSetLayout, kFramesInFlight> layouts{};
    layouts.fill(bindless_set_layout_);
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = bindless_pool_;
    dsai.descriptorSetCount = kFramesInFlight;
    dsai.pSetLayouts = layouts.data();
    if (!vk_ok(vkAllocateDescriptorSets(device_, &dsai, bindless_sets_.data()), "bindless desc sets")) {
        bindless_sets_.fill(VK_NULL_HANDLE);
        shutdown_bindless();
        return false;
    }
    bindless_registered_.assign(kBindlessTextureCap, 0u);
    return true;
}

void VulkanDevice::shutdown_bindless() {
    bindless_registered_.clear();
    bindless_sets_.fill(VK_NULL_HANDLE);
    if (bindless_pool_) {
        vkDestroyDescriptorPool(device_, bindless_pool_, nullptr);
        bindless_pool_ = VK_NULL_HANDLE;
    }
    if (bindless_set_layout_) {
        vkDestroyDescriptorSetLayout(device_, bindless_set_layout_, nullptr);
        bindless_set_layout_ = VK_NULL_HANDLE;
    }
}

void VulkanDevice::write_bindless(VkDescriptorSet set, u32 id, const Texture& t) {
    VkDescriptorImageInfo ii{};
    ii.sampler = material_sampler_;
    ii.imageView = t.image.view;
    ii.imageLayout = t.layout;
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = 0;
    w.dstArrayElement = id;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
}

void VulkanDevice::register_bindless_texture(u32 id, const Texture& t) {
    if (!bindless_sets_[0] || id == 0u || id >= kBindlessTextureCap) return;
    if (!t.sampled || !t.image.view || is_depth(t.format) || t.array_layers != 1u || t.depth != 1u) {
        return;
    }
    if (t.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && t.layout != VK_IMAGE_LAYOUT_GENERAL) {
        return;
    }
    // A new id is not referenced by any submitted frame yet, so every set can take it now.
    for (VkDescriptorSet s : bindless_sets_) write_bindless(s, id, t);
    bindless_registered_[id] = 1u;
}

// Called right after frame `slot`'s fence: its set is idle, so the streamed images swapped since its last use
// can be written in. Once every set shows the new image, the old one is retired with this frame's resources
// (freed the next time this slot's fence passes, after every frame that could still read it).
void VulkanDevice::apply_bindless_swaps(u32 slot, bool all_slots) {
    if (bindless_swaps_.empty()) return;
    usize keep = 0;
    for (usize i = 0; i < bindless_swaps_.size(); ++i) {
        BindlessSwap& s = bindless_swaps_[i];
        Texture* t = textures_.get(s.id);
        const bool live = t && t->stream_serial == s.serial;
        for (u32 k = 0; k < kFramesInFlight; ++k) {
            if ((all_slots || k == slot) && (s.slots_left & (1u << k))) {
                if (live && bindless_sets_[k] && s.id < bindless_registered_.size() && bindless_registered_[s.id]) {
                    write_bindless(bindless_sets_[k], s.id, *t);
                }
                s.slots_left &= ~(1u << k);
            }
        }
        if (s.slots_left == 0u) {
            if (all_slots) {
                destroy_image(s.old_image); // caller made the GPU idle
            } else {
                frames_[slot].retired_images.push_back(std::move(s.old_image));
            }
            if (live) t->swap_pending = false;
        } else {
            if (keep != i) bindless_swaps_[keep] = std::move(s);
            ++keep;
        }
    }
    bindless_swaps_.resize(keep);
}

u32 VulkanDevice::bindless_texture_index(TextureHandle handle) const noexcept {
    if (!bindless_sets_[0] || !handle.valid() || handle.id >= bindless_registered_.size()) {
        return 0u;
    }
    return bindless_registered_[handle.id] ? handle.id : 0u;
}

std::optional<u32> VulkanDevice::find_memory_type(u32 type_bits, VkMemoryPropertyFlags props) const {
    for (u32 i = 0; i < mem_props_.memoryTypeCount; ++i) {
        if ((type_bits & (1u << i)) && (mem_props_.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return std::nullopt;
}

bool VulkanDevice::allocate_image(VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect,
                                  VkExtent2D extent, Image& out, u32 mip_levels, VkImageCreateFlags flags,
                                  u32 array_layers, bool is_array, u32 depth) {
    const bool is_3d = depth > 1u;
    const u32 layers = is_3d ? 1u : std::max(1u, array_layers);
    VkImageCreateInfo ici{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ici.flags = flags;
    ici.imageType = is_3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    ici.format = format;
    ici.extent = {extent.width, extent.height, std::max(1u, depth)};
    ici.mipLevels = mip_levels;
    ici.arrayLayers = layers;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = usage;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!vk_ok(vkCreateImage(device_, &ici, nullptr, &out.image), "vkCreateImage")) {
        return false;
    }
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device_, out.image, &req);
    const auto type = find_memory_type(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    bool bound = false;
    VkResult first_bind_res = VK_SUCCESS;
    if (type && mem_pool_.allocate(device_, req.size, req.alignment, *type, false, false, true, out.alloc)) {
        first_bind_res = vkBindImageMemory(device_, out.image, out.alloc.memory, out.alloc.offset);
        if (first_bind_res == VK_SUCCESS) {
            bound = true;
        } else {
            mem_pool_.free(device_, out.alloc);
            out.alloc = {};
        }
    }
    if (!bound) {
        // Low-VRAM fallback (e.g. 1-2 GB GT 740): recreate the VkImage (never re-bind after a failed bind)
        // and spill overflow images into a true non-DEVICE_LOCAL system-RAM heap via dedicated allocation.
        if (first_bind_res != VK_SUCCESS) {
            vkDestroyImage(device_, out.image, nullptr);
            out.image = VK_NULL_HANDLE;
            if (!vk_ok(vkCreateImage(device_, &ici, nullptr, &out.image), "vkCreateImage (spillover)")) {
                return false;
            }
            vkGetImageMemoryRequirements(device_, out.image, &req);
        }
        std::optional<u32> sys_type;
        for (u32 pass = 0; pass < 2 && !sys_type; ++pass) {
            for (u32 i = 0; i < mem_props_.memoryTypeCount; ++i) {
                if ((req.memoryTypeBits & (1u << i)) == 0u) continue;
                const u32 heap_idx = mem_props_.memoryTypes[i].heapIndex;
                if (heap_idx >= mem_props_.memoryHeapCount) continue;
                if ((mem_props_.memoryHeaps[heap_idx].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0u) continue;
                const VkMemoryPropertyFlags pf = mem_props_.memoryTypes[i].propertyFlags;
                if (pass == 0 && pf != 0u) continue;
                sys_type = i;
                break;
            }
        }
        if (vram_spill_warnings_ < 8u) {
            ++vram_spill_warnings_;
            NOVA_WARN("RHI", "VRAM spillover for {}x{} fmt={} mips={} ({:.2f} MB, firstBind={}) -> sys memType={}",
                      extent.width, extent.height, static_cast<int>(format), mip_levels,
                      static_cast<f64>(req.size) / (1024.0 * 1024.0), static_cast<int>(first_bind_res),
                      sys_type ? static_cast<int>(*sys_type) : -1);
        }
        if (!sys_type ||
            !mem_pool_.allocate(device_, req.size, req.alignment, *sys_type, false, false, true, out.alloc, true) ||
            !vk_ok(vkBindImageMemory(device_, out.image, out.alloc.memory, out.alloc.offset), "vkBindImageMemory (sys)")) {
            NOVA_ERROR("RHI", "allocate_image failed for {}x{} fmt={} mips={} ({:.2f} MB)",
                       extent.width, extent.height, static_cast<int>(format), mip_levels,
                       static_cast<f64>(req.size) / (1024.0 * 1024.0));
            return false;
        }
    }
    VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vci.image = out.image;
    vci.viewType = is_3d ? VK_IMAGE_VIEW_TYPE_3D
                         : ((layers > 1u || is_array) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
    vci.format = format;
    vci.subresourceRange = {aspect, 0, mip_levels, 0, layers};
    return vk_ok(vkCreateImageView(device_, &vci, nullptr, &out.view), "vkCreateImageView");
}

void VulkanDevice::destroy_image(Image& img) {
    if (img.view) vkDestroyImageView(device_, img.view, nullptr);
    if (img.image) vkDestroyImage(device_, img.image, nullptr);
    mem_pool_.free(device_, img.alloc);
    img = {};
}

bool VulkanDevice::create_depth() {
    return allocate_image(kDepthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, extent_,
                          depth_);
}

bool VulkanDevice::create_offscreen_target() {
    extent_ = {desc_.width, desc_.height};
    color_format_ = kOffscreenFormat;
    return allocate_image(kOffscreenFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                          VK_IMAGE_ASPECT_COLOR_BIT, extent_, offscreen_);
}

bool VulkanDevice::create_swapchain() {
    vkDeviceWaitIdle(device_);
    VkSurfaceCapabilitiesKHR caps;
    if (!vk_ok(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps), "surface capabilities")) {
        return false;
    }
    VkExtent2D extent = caps.currentExtent;
    if (extent.width == 0xFFFFFFFFu) {
        extent.width = std::clamp(desc_.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(desc_.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) {
        swapchain_dirty_ = true; // minimized; retry next frame
        return true;
    }

    u32 count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &count, formats.data());
    VkSurfaceFormatKHR format = formats.at(0);
    for (const auto& f : formats) {
        if ((f.format == VK_FORMAT_B8G8R8A8_SRGB || f.format == VK_FORMAT_R8G8B8A8_SRGB) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            format = f;
            break;
        }
    }

    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &count, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR; // always supported
    if (!desc_.vsync) {
        for (VkPresentModeKHR want : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}) {
            if (std::ranges::find(modes, want) != modes.end()) {
                mode = want;
                break;
            }
        }
    }

    u32 image_count = caps.minImageCount + 1;
    if (caps.maxImageCount != 0) {
        image_count = std::min(image_count, caps.maxImageCount);
    }

    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_;
    ci.minImageCount = image_count;
    ci.imageFormat = format.format;
    ci.imageColorSpace = format.colorSpace;
    ci.imageExtent = extent;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = swapchain_;

    VkSwapchainKHR new_swapchain = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateSwapchainKHR(device_, &ci, nullptr, &new_swapchain), "vkCreateSwapchainKHR")) {
        return false;
    }
    destroy_targets();
    if (swapchain_) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
    }
    swapchain_ = new_swapchain;
    extent_ = extent;
    color_format_ = format.format;
    if (mode != present_mode_ || !swapchain_logged_) {
        swapchain_logged_ = true;
        NOVA_INFO("RHI", "swapchain {}x{} | present mode {} | {} images", extent.width, extent.height,
                  mode == VK_PRESENT_MODE_FIFO_KHR ? "FIFO (vsync)"
                  : mode == VK_PRESENT_MODE_MAILBOX_KHR ? "MAILBOX" : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "IMMEDIATE" : "other",
                  image_count);
    }
    present_mode_ = mode;

    vkGetSwapchainImagesKHR(device_, swapchain_, &count, nullptr);
    swap_images_.resize(count);
    vkGetSwapchainImagesKHR(device_, swapchain_, &count, swap_images_.data());
    for (VkImage img : swap_images_) {
        VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vci.image = img;
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = color_format_;
        vci.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView view = VK_NULL_HANDLE;
        VkSemaphore sem = VK_NULL_HANDLE;
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (!vk_ok(vkCreateImageView(device_, &vci, nullptr, &view), "swapchain view") ||
            !vk_ok(vkCreateSemaphore(device_, &sci, nullptr, &sem), "vkCreateSemaphore")) {
            return false;
        }
        swap_views_.push_back(view);
        render_finished_.push_back(sem);
    }
    swapchain_dirty_ = false;
    return create_depth();
}

void VulkanDevice::destroy_targets() {
    for (VkImageView v : swap_views_) vkDestroyImageView(device_, v, nullptr);
    for (VkSemaphore s : render_finished_) vkDestroySemaphore(device_, s, nullptr);
    swap_views_.clear();
    render_finished_.clear();
    swap_images_.clear();
    destroy_image(depth_);
}

VulkanDevice::~VulkanDevice() {
    if (device_) {
        if (upload_batch_cmd_ != VK_NULL_HANDLE) {
            flush_upload_batch(false);
        }
        (void)retire_upload(true);
        vkDeviceWaitIdle(device_);
        stop_stream_worker();
        apply_bindless_swaps(0, true);
        shutdown_async_readback();
        flush_pipeline_cache(PipelineCacheKind::Main);
        flush_pipeline_cache(PipelineCacheKind::PathTracing);
        if (pipeline_cache_) {
            vkDestroyPipelineCache(device_, pipeline_cache_, nullptr);
            pipeline_cache_ = VK_NULL_HANDLE;
        }
        if (pt_pipeline_cache_) {
            vkDestroyPipelineCache(device_, pt_pipeline_cache_, nullptr);
            pt_pipeline_cache_ = VK_NULL_HANDLE;
        }
        shutdown_dlss();
        shutdown_bc_forge();
        shutdown_bindless();
        buffers_.for_each([&](Buffer& b) { destroy_raw_buffer(b); });
        shaders_.for_each([&](Shader& s) { vkDestroyShaderModule(device_, s.module, nullptr); });
        pipelines_.for_each([&](Pipeline& p) {
            vkDestroyPipeline(device_, p.pipeline, nullptr);
            vkDestroyPipelineLayout(device_, p.layout, nullptr);
            if (p.set_layout) vkDestroyDescriptorSetLayout(device_, p.set_layout, nullptr);
        });
        textures_.for_each([&](Texture& t) { destroy_image(t.image); });
        blases_.for_each([&](Accel& a) { destroy_accel(a); });
        tlases_.for_each([&](Accel& a) { destroy_accel(a); });
        flush_all_retired();
        for (auto& [k, rp] : render_pass_cache_) {
            if (rp) vkDestroyRenderPass(device_, rp, nullptr);
        }
        render_pass_cache_.clear();
        if (linear_sampler_) vkDestroySampler(device_, linear_sampler_, nullptr);
        if (nearest_sampler_) vkDestroySampler(device_, nearest_sampler_, nullptr);
        if (material_sampler_) vkDestroySampler(device_, material_sampler_, nullptr);
        destroy_targets();
        destroy_image(offscreen_);
        if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        if (query_pool_) vkDestroyQueryPool(device_, query_pool_, nullptr);
        if (blas_compact_pool_) vkDestroyQueryPool(device_, blas_compact_pool_, nullptr);
        destroy_raw_buffer(ring_staging_);
        if (upload_fence_) vkDestroyFence(device_, upload_fence_, nullptr);
        if (upload_pool_) vkDestroyCommandPool(device_, upload_pool_, nullptr);
        for (Frame& f : frames_) {
            for (VkDescriptorPool dp : f.descriptor_pools) {
                if (dp) vkDestroyDescriptorPool(device_, dp, nullptr);
            }
            f.descriptor_pools.clear();
            if (f.image_available) vkDestroySemaphore(device_, f.image_available, nullptr);
            if (f.fence) vkDestroyFence(device_, f.fence, nullptr);
            if (f.pool) vkDestroyCommandPool(device_, f.pool, nullptr);
        }
        mem_pool_.destroy_all(device_);
        vkDestroyDevice(device_, nullptr);
    }
    if (instance_) {
        if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
        if (messenger_) vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
        vkDestroyInstance(instance_, nullptr);
    }
}


// ---------------------------------------------------------------- frames

void VulkanDevice::resize(u32 width, u32 height) {
    desc_.width = width;
    desc_.height = height;
    if (surface_) {
        swapchain_dirty_ = true;
    } else if (width != extent_.width || height != extent_.height) {
        vkDeviceWaitIdle(device_);
        destroy_image(offscreen_);
        destroy_image(depth_);
        back_buffer_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        NOVA_VERIFY(create_offscreen_target() && create_depth(), "offscreen target resize failed");
    }
}

CommandList* VulkanDevice::begin_frame() {
    NOVA_ASSERT(!frame_active_, "begin_frame called twice");
    if (device_lost_) {
        return nullptr;
    }
    if (swapchain_dirty_ && (!create_swapchain() || swapchain_dirty_)) {
        return nullptr; // still minimized or recreation failed
    }
    Frame& f = frames_[frame_index_];
    const VkResult wait_r = vkWaitForFences(device_, 1, &f.fence, VK_TRUE, UINT64_MAX);
    if (wait_r == VK_ERROR_DEVICE_LOST) {
        device_lost_ = true;
        NOVA_ERROR("RHI", "Vulkan device lost while waiting for frame fence");
        return nullptr;
    }
    // Safe deferred cleanup: GPU has finished all work from the previous use of this frame slot!
    flush_frame_retired(f);
    apply_bindless_swaps(frame_index_, false);
    // A deferred upload batch that the GPU already finished is recycled here at no cost (never waits).
    if (upload_inflight_ && upload_batch_cmd_ == VK_NULL_HANDLE) (void)retire_upload(false);

    if (f.timestamps_pending) {
        const u32 count = std::min(f.next_query, kQueriesPerFrame);
        std::array<u64, kQueriesPerFrame> ts{};
        if (count >= 2 &&
            vkGetQueryPoolResults(device_, query_pool_, frame_index_ * kQueriesPerFrame, count, count * sizeof(u64),
                                  ts.data(), sizeof(u64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            const u64 delta = ((ts[1] & timestamp_mask_) - (ts[0] & timestamp_mask_)) & timestamp_mask_;
            gpu_ms_ = static_cast<f64>(delta) * timestamp_period_ns_ / 1e6;
            last_pass_timings_.clear();
            last_pass_timings_.reserve(f.timers.size());
            for (const PassTimerSlot& slot : f.timers) {
                if (slot.start_q < count && slot.end_q < count) {
                    const u64 d =
                        ((ts[slot.end_q] & timestamp_mask_) - (ts[slot.start_q] & timestamp_mask_)) & timestamp_mask_;
                    last_pass_timings_.push_back({slot.name, static_cast<f64>(d) * timestamp_period_ns_ / 1e6});
                }
            }
        }
        f.timestamps_pending = false;
    }

    if (swapchain_) {
        const VkResult r =
            vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, f.image_available, VK_NULL_HANDLE, &image_index_);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            swapchain_dirty_ = true;
            return nullptr;
        }
        if (r != VK_SUBOPTIMAL_KHR && !vk_ok(r, "vkAcquireNextImageKHR")) {
            return nullptr;
        }
    }

    vkResetFences(device_, 1, &f.fence);
    vkResetCommandPool(device_, f.pool, 0);
    for (VkDescriptorPool dp : f.descriptor_pools) {
        vkResetDescriptorPool(device_, dp, 0);
    }
    f.active_pool_idx = 0;
    cmd_list_.descriptors = f.descriptor_pools.empty() ? VK_NULL_HANDLE : f.descriptor_pools[0];
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(f.cmd, &bi);
    f.timers.clear();
    f.next_query = 2;
    active_timer_stack_.clear();
    if (info_.gpu_timing) {
        vkCmdResetQueryPool(f.cmd, query_pool_, frame_index_ * kQueriesPerFrame, kQueriesPerFrame);
        cmd_write_timestamp_compat(f.cmd, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, query_pool_,
                                   frame_index_ * kQueriesPerFrame);
    }

    back_buffer_layout = VK_IMAGE_LAYOUT_UNDEFINED; // contents are cleared each frame
    cmd_list_.cmd = f.cmd;
    cmd_list_.bound = nullptr;
    frame_active_ = true;
    return &cmd_list_;
}

void VulkanDevice::end_frame() {
    NOVA_ASSERT(frame_active_, "end_frame without begin_frame");
    NOVA_ASSERT(!cmd_list_.in_pass, "render pass still open at end_frame");
    Frame& f = frames_[frame_index_];

    const VkImageLayout final_layout = swapchain_ ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    const auto barrier = image_barrier(
        back_buffer_image(), VK_IMAGE_ASPECT_COLOR_BIT, back_buffer_layout, final_layout,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        swapchain_ ? VK_PIPELINE_STAGE_2_NONE : VK_PIPELINE_STAGE_2_TRANSFER_BIT,
        swapchain_ ? VK_ACCESS_2_NONE : VK_ACCESS_2_TRANSFER_READ_BIT);
    cmd_barriers(f.cmd, {&barrier, 1});
    back_buffer_layout = final_layout;

    if (info_.gpu_timing) {
        cmd_write_timestamp_compat(f.cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, query_pool_,
                                   frame_index_ * kQueriesPerFrame + 1);
    }
    vkEndCommandBuffer(f.cmd);

    const VkResult sub_r = submit_single_cmd(
        queue_, f.cmd,
        swapchain_ ? f.image_available : VK_NULL_HANDLE,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        swapchain_ ? render_finished_[image_index_] : VK_NULL_HANDLE,
        f.fence);
    if (!vk_ok(sub_r, "vkQueueSubmit")) {
        // Fence was reset before submit and will never be signaled; mark device lost so next frame does not hang forever!
        device_lost_ = true;
        frame_active_ = false;
        return;
    }
    f.timestamps_pending = info_.gpu_timing;

    if (swapchain_) {
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &render_finished_[image_index_];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image_index_;
        const VkResult r = vkQueuePresentKHR(queue_, &present);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) {
            swapchain_dirty_ = true;
        } else if (r != VK_SUBOPTIMAL_KHR) {
            vk_ok(r, "vkQueuePresentKHR");
        }
    }
    frame_index_ = (frame_index_ + 1) % kFramesInFlight;
    frame_active_ = false;
}

bool VulkanDevice::read_back(std::vector<u8>& rgba) {
    if (swapchain_ || back_buffer_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        NOVA_ERROR("RHI", "read_back needs a headless device with at least one finished frame");
        return false;
    }
    vkDeviceWaitIdle(device_);
    const usize bytes = static_cast<usize>(extent_.width) * extent_.height * 4;
    Buffer staging;
    if (!create_raw_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, staging)) {
        return false;
    }

    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = frames_[frame_index_].pool; // idle after wait above
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &ai, &cmd);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {extent_.width, extent_.height, 1};
    vkCmdCopyImageToBuffer(cmd, offscreen_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &region);
    vkEndCommandBuffer(cmd);

    VkCommandBufferSubmitInfo cmd_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd_info.commandBuffer = cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd_info;
    const bool ok = vk_ok(submit_single_cmd(queue_, cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, VK_NULL_HANDLE), "readback submit") &&
                    vk_ok(vkQueueWaitIdle(queue_), "vkQueueWaitIdle");
    vkFreeCommandBuffers(device_, frames_[frame_index_].pool, 1, &cmd);
    if (ok) {
        rgba.resize(bytes);
        std::memcpy(rgba.data(), staging.mapped, bytes);
    }
    destroy_raw_buffer(staging);
    return ok;
}

bool VulkanDevice::readback_texture(TextureHandle handle, std::vector<u8>& bytes,
                                    u32& width, u32& height, Format& format) {
    Texture* t = textures_.get(handle.id);
    if (!t || !t->image.image || is_depth(t->format)) {
        NOVA_ERROR("RHI", "readback_texture: invalid color texture handle");
        return false;
    }
    u32 bpp = 0;
    Format out_fmt = Format::Undefined;
    switch (t->format) {
        case VK_FORMAT_R8G8B8A8_SRGB:           bpp = 4;  out_fmt = Format::RGBA8_sRGB; break;
        case VK_FORMAT_R8G8B8A8_UNORM:          bpp = 4;  out_fmt = Format::RGBA8_Unorm; break;
        case VK_FORMAT_R16G16B16A16_SFLOAT:     bpp = 8;  out_fmt = Format::RGBA16_Float; break;
        case VK_FORMAT_R32G32B32A32_SFLOAT:     bpp = 16; out_fmt = Format::RGBA32_Float; break;
        default:
            NOVA_ERROR("RHI", "readback_texture: unsupported VkFormat {}", static_cast<int>(t->format));
            return false;
    }
    vkDeviceWaitIdle(device_);
    const usize total_bytes = static_cast<usize>(t->extent.width) * t->extent.height * bpp;
    Buffer staging;
    if (!create_raw_buffer(total_bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, staging)) {
        return false;
    }

    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = frames_[frame_index_].pool;
    ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(device_, &ai, &cmd);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);

    const VkImageLayout orig_layout = t->layout;
    const VkImageLayout restore_layout =
        (orig_layout != VK_IMAGE_LAYOUT_UNDEFINED)
            ? orig_layout
            : (t->sampled ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);

    if (orig_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        const VkImageMemoryBarrier2 to_src = image_barrier(
            t->image.image, VK_IMAGE_ASPECT_COLOR_BIT, orig_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        cmd_barriers(cmd, {&to_src, 1});
    }

    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {t->extent.width, t->extent.height, 1};
    vkCmdCopyImageToBuffer(cmd, t->image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging.buffer, 1, &region);

    if (restore_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        const VkImageMemoryBarrier2 to_back = image_barrier(
            t->image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, restore_layout,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
        cmd_barriers(cmd, {&to_back, 1});
        t->layout = restore_layout;
    }

    vkEndCommandBuffer(cmd);
    VkCommandBufferSubmitInfo cmd_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
    cmd_info.commandBuffer = cmd;
    VkSubmitInfo2 submit{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &cmd_info;
    const bool ok = vk_ok(submit_single_cmd(queue_, cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE, VK_NULL_HANDLE), "readback_texture submit") &&
                    vk_ok(vkQueueWaitIdle(queue_), "readback_texture wait");
    vkFreeCommandBuffers(device_, frames_[frame_index_].pool, 1, &cmd);
    if (ok) {
        width = t->extent.width;
        height = t->extent.height;
        format = out_fmt;
        bytes.resize(total_bytes);
        std::memcpy(bytes.data(), staging.mapped, total_bytes);
    }
    destroy_raw_buffer(staging);
    return ok;
}


void VulkanDevice::begin_pass_timer_cmd(VkCommandBuffer cmd, const char* name) {
    if (!info_.gpu_timing || !query_pool_) return;
    Frame& f = frames_[frame_index_];
    if (f.next_query + 2 > kQueriesPerFrame) return;
    const u32 sq = f.next_query++;
    cmd_write_timestamp_compat(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, query_pool_,
                         frame_index_ * kQueriesPerFrame + sq);
    active_timer_stack_.push_back(f.timers.size());
    f.timers.push_back({name, sq, sq});
}

void VulkanDevice::end_pass_timer_cmd(VkCommandBuffer cmd) {
    if (!info_.gpu_timing || !query_pool_ || active_timer_stack_.empty()) return;
    Frame& f = frames_[frame_index_];
    const usize idx = active_timer_stack_.back();
    active_timer_stack_.pop_back();
    if (idx >= f.timers.size() || f.next_query >= kQueriesPerFrame) return;
    const u32 eq = f.next_query++;
    cmd_write_timestamp_compat(cmd, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, query_pool_,
                         frame_index_ * kQueriesPerFrame + eq);
    f.timers[idx].end_q = eq;
}

bool VulkanDevice::init_async_readback(u32 width, u32 height) {
    shutdown_async_readback();
    if (width == 0 || height == 0) {
        return false;
    }
    const usize bytes = static_cast<usize>(width) * height * 4u;
    for (u32 i = 0; i < kFramesInFlight; ++i) {
        if (!create_raw_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, async_rb_bufs_[i], true)) {
            shutdown_async_readback();
            return false;
        }
    }
    async_rb_w_ = width;
    async_rb_h_ = height;
    return true;
}

void VulkanDevice::shutdown_async_readback() {
    if (device_ && (async_rb_w_ > 0 || async_rb_h_ > 0)) {
        vkDeviceWaitIdle(device_);
    }
    for (Buffer& b : async_rb_bufs_) {
        if (b.buffer) {
            destroy_raw_buffer(b);
        }
    }
    async_rb_w_ = 0;
    async_rb_h_ = 0;
}

const u8* VulkanDevice::map_async_readback(u32 slot, u32& width, u32& height) const noexcept {
    if (slot >= kFramesInFlight || !async_rb_bufs_[slot].mapped || async_rb_w_ == 0 || async_rb_h_ == 0) {
        return nullptr;
    }
    width = async_rb_w_;
    height = async_rb_h_;
    return static_cast<const u8*>(async_rb_bufs_[slot].mapped);
}

void VulkanDevice::copy_texture_to_readback_cmd(VkCommandBuffer cmd, TextureHandle handle, u32 slot) {
    if (slot >= kFramesInFlight || !async_rb_bufs_[slot].buffer) return;
    Texture* t = textures_.get(handle.id);
    if (!t || !t->image.image || t->extent.width != async_rb_w_ || t->extent.height != async_rb_h_) return;

    const VkImageLayout orig_layout = t->layout;
    const VkImageLayout restore_layout =
        t->sampled ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    if (orig_layout != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL) {
        const VkImageMemoryBarrier2 to_src = image_barrier(
            t->image.image, VK_IMAGE_ASPECT_COLOR_BIT, orig_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        cmd_barriers(cmd, {&to_src, 1});
    }

    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {async_rb_w_, async_rb_h_, 1};
    vkCmdCopyImageToBuffer(cmd, t->image.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, async_rb_bufs_[slot].buffer, 1, &region);

    const VkImageMemoryBarrier2 to_back = image_barrier(
        t->image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, restore_layout,
        VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    cmd_barriers(cmd, {&to_back, 1});
    t->layout = restore_layout;
}

Device::VramStats VulkanDevice::vram_stats() const noexcept {
    VramStats out{};
    out.total_bytes = device_local_vram_bytes_;
    out.budget_bytes = device_local_vram_bytes_;
    if (!physical_) return out;
    if (has_memory_budget_ && vkGetPhysicalDeviceMemoryProperties2 != nullptr) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 props2{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2, &budget};
        vkGetPhysicalDeviceMemoryProperties2(physical_, &props2);
        u64 used = 0, bud = 0, tot = 0;
        const auto& mp = props2.memoryProperties;
        for (u32 i = 0; i < mp.memoryHeapCount; ++i) {
            if (mp.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
                used += budget.heapUsage[i];
                bud  += budget.heapBudget[i];
                tot  += mp.memoryHeaps[i].size;
            }
        }
        if (tot > 0) {
            out.used_bytes = used;
            out.budget_bytes = bud > 0 ? bud : tot;
            out.total_bytes = tot;
        }
    }
    return out;
}


} // namespace nova::rhi::vk_detail

namespace nova::rhi {

std::unique_ptr<Device> Device::create(const DeviceDesc& desc) {
    auto device = std::make_unique<vk_detail::VulkanDevice>(desc);
    if (!device->init()) {
        return nullptr;
    }
    return device;
}

} // namespace nova::rhi
