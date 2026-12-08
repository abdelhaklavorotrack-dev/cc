#include "vulkan_device_internal.hpp"

namespace nova::rhi::vk_detail {

PipelineHandle VulkanDevice::create_compute_pipeline(const ComputePipelineDesc& desc) {
    Shader* cs = shaders_.get(desc.compute_shader.id);
    NOVA_VERIFY(cs && cs->stage == ShaderStage::Compute, "invalid compute shader handle");
    NOVA_VERIFY(desc.push_constant_size <= 128, "push constants exceed 128 bytes");

    Pipeline p;
    p.bindings = desc.bindings;
    p.push_constant_size = desc.push_constant_size;
    p.is_compute = true;

    if (!desc.bindings.empty()) {
        std::vector<VkDescriptorSetLayoutBinding> b;
        b.reserve(desc.bindings.size());
        for (const BindingDesc& d : desc.bindings) {
            VkDescriptorSetLayoutBinding vk{};
            vk.binding = d.binding;
            vk.descriptorCount = 1;
            vk.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            if (d.type == BindingType::UniformBuffer) {
                vk.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            } else if (d.type == BindingType::StorageBuffer) {
                vk.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            } else if (d.type == BindingType::AccelerationStructure) {
                vk.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
            } else if (d.type == BindingType::StorageImage) {
                vk.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            } else {
                vk.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                vk.pImmutableSamplers = d.filter == Filter::Nearest ? &nearest_sampler_
                                      : (d.filter == Filter::Material ? &material_sampler_ : &linear_sampler_);
            }
            b.push_back(vk);
        }
        VkDescriptorSetLayoutCreateInfo dsl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dsl.bindingCount = static_cast<u32>(b.size());
        dsl.pBindings = b.data();
        if (!vk_ok(vkCreateDescriptorSetLayout(device_, &dsl, nullptr, &p.set_layout), "vkCreateDescriptorSetLayout")) {
            return {};
        }
    }

    VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    VkDescriptorSetLayout set_layouts[2] = {p.set_layout, VK_NULL_HANDLE};
    if (p.set_layout) {
        plci.setLayoutCount = 1;
        if (desc.use_bindless_textures && bindless_set_layout_) {
            set_layouts[1] = bindless_set_layout_;
            plci.setLayoutCount = 2;
            p.uses_bindless = true;
        }
        plci.pSetLayouts = set_layouts;
    }
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, desc.push_constant_size};
    if (desc.push_constant_size > 0) {
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcr;
    }
    if (!vk_ok(vkCreatePipelineLayout(device_, &plci, nullptr, &p.layout), "vkCreatePipelineLayout")) {
        if (p.set_layout) vkDestroyDescriptorSetLayout(device_, p.set_layout, nullptr);
        return {};
    }

    VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpci.stage.module = cs->module;
    cpci.stage.pName = cs->entry.c_str();
    cpci.layout = p.layout;
    if (!vk_ok(vkCreateComputePipelines(device_, pipeline_cache_, 1, &cpci, nullptr, &p.pipeline), "vkCreateComputePipelines")) {
        vkDestroyPipelineLayout(device_, p.layout, nullptr);
        if (p.set_layout) vkDestroyDescriptorSetLayout(device_, p.set_layout, nullptr);
        return {};
    }
    std::lock_guard<std::mutex> lock(resource_mutex_);
    return {pipelines_.add(std::move(p))};
}

namespace {

struct PsoFileHeader {
    char magic[8];
    u32 vendor_id;
    u32 device_id;
    u32 driver_version;
    u8 uuid[VK_UUID_SIZE];
};

// The PT mega-shaders (rtPathTraceFS & friends) add hundreds of MB of driver SASS. Keeping them in
// their own cache file means the boot cache stays small *and* the PT entries are never rejected by a
// combined size guard (which used to silently force a full cold recompile every launch).
constexpr usize kMainPsoCacheCap = 768ull * 1024ull * 1024ull;
constexpr usize kPtPsoCacheCap = 1536ull * 1024ull * 1024ull;

std::vector<u8> load_pso_blob(const std::filesystem::path& path, u32 vendor_id, u32 device_id, u32 driver_version,
                              const std::array<u8, VK_UUID_SIZE>& uuid, usize max_bytes) {
    std::vector<u8> blob;
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in.is_open()) {
        return blob;
    }
    const auto sz = in.tellg();
    if (sz <= static_cast<std::streamoff>(sizeof(PsoFileHeader)) || static_cast<usize>(sz) > max_bytes) {
        NOVA_WARN("RHI", "PSO cache {} is {:.1f} MB (cap {:.0f} MB); ignoring it", path.string(),
                  static_cast<f64>(sz) / (1024.0 * 1024.0), static_cast<f64>(max_bytes) / (1024.0 * 1024.0));
        return blob;
    }
    in.seekg(0, std::ios::beg);
    PsoFileHeader hdr{};
    in.read(reinterpret_cast<char*>(&hdr), sizeof(hdr));
    if (std::memcmp(hdr.magic, "NOVAPSO1", 8) != 0 || hdr.vendor_id != vendor_id || hdr.device_id != device_id ||
        hdr.driver_version != driver_version || std::memcmp(hdr.uuid, uuid.data(), VK_UUID_SIZE) != 0) {
        return blob;
    }
    blob.resize(static_cast<usize>(sz) - sizeof(PsoFileHeader));
    in.read(reinterpret_cast<char*>(blob.data()), static_cast<std::streamsize>(blob.size()));
    if (!in) {
        blob.clear();
    }
    return blob;
}

bool save_pso_blob(const std::filesystem::path& path, const void* data, usize size, u32 vendor_id, u32 device_id,
                   u32 driver_version, const std::array<u8, VK_UUID_SIZE>& uuid) {
    PsoFileHeader hdr{};
    std::memcpy(hdr.magic, "NOVAPSO1", 8);
    hdr.vendor_id = vendor_id;
    hdr.device_id = device_id;
    hdr.driver_version = driver_version;
    std::memcpy(hdr.uuid, uuid.data(), VK_UUID_SIZE);

    const std::filesystem::path tmp_path = path.string() + ".tmp";
    std::ofstream out(tmp_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        return false;
    }
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    out.close();
    if (out.fail()) {
        return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp_path, path, ec);
    if (ec) {
        std::filesystem::remove(path, ec);
        ec.clear();
        std::filesystem::rename(tmp_path, path, ec);
    }
    return !ec;
}

} // namespace

void VulkanDevice::init_pipeline_cache() {
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(physical_, &props);
    pso_vendor_id_ = props.vendorID;
    pso_device_id_ = props.deviceID;
    pso_driver_version_ = props.driverVersion;
    std::memcpy(pso_uuid_.data(), props.pipelineCacheUUID, VK_UUID_SIZE);

    // Resolve per-user local cache path: %LOCALAPPDATA%\NOVA-LuminaRT\pso_cache_v1.bin (+ PT cache)
    std::filesystem::path cache_dir;
    if (const char* local_app = std::getenv("LOCALAPPDATA"); local_app && *local_app) {
        cache_dir = std::filesystem::path(local_app) / "NOVA-LuminaRT";
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        cache_dir = std::filesystem::path(home) / ".cache" / "NOVA-LuminaRT";
    } else {
        cache_dir = std::filesystem::current_path() / ".nova_cache";
    }
    std::error_code ec;
    std::filesystem::create_directories(cache_dir, ec);
    pipeline_cache_path_ = cache_dir / "pso_cache_v1.bin";
    pt_pipeline_cache_path_ = cache_dir / "pso_cache_pt_v1.bin";

    pso_initial_blob_ = load_pso_blob(pipeline_cache_path_, pso_vendor_id_, pso_device_id_, pso_driver_version_,
                                      pso_uuid_, kMainPsoCacheCap);

    VkPipelineCacheCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (!pso_initial_blob_.empty()) {
        pci.initialDataSize = pso_initial_blob_.size();
        pci.pInitialData = pso_initial_blob_.data();
    }
    if (vk_ok(vkCreatePipelineCache(device_, &pci, nullptr, &pipeline_cache_), "vkCreatePipelineCache")) {
        pso_stats_.loaded_from_disk = !pso_initial_blob_.empty();
        pso_stats_.disk_bytes = pso_initial_blob_.size();
        // Release raw disk buffer immediately now that Vulkan driver owns the cache (saves ~310 MB RAM!)
        std::vector<u8>().swap(pso_initial_blob_);
        if (pso_stats_.loaded_from_disk) {
            NOVA_INFO("RHI", "NOVA ZERO-WAIT PSO Cache HIT: {:.2f} MB loaded ({})",
                      static_cast<f64>(pso_stats_.disk_bytes) / (1024.0 * 1024.0),
                      pipeline_cache_path_.string());
        } else {
            NOVA_INFO("RHI", "NOVA ZERO-WAIT PSO Cache COLD: will persist to {}", pipeline_cache_path_.string());
        }
    }
}

// Lazily create the Path Tracing cache (called under pso_mutex_). Doing this on first PT use keeps the
// zero-wait boot free of a huge cache read, while still making every later launch a pure cache hit.
void VulkanDevice::ensure_pt_pipeline_cache_locked() {
    if (pt_pipeline_cache_ != VK_NULL_HANDLE) {
        return;
    }
    std::vector<u8> blob = load_pso_blob(pt_pipeline_cache_path_, pso_vendor_id_, pso_device_id_,
                                         pso_driver_version_, pso_uuid_, kPtPsoCacheCap);
    VkPipelineCacheCreateInfo pci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    if (!blob.empty()) {
        pci.initialDataSize = blob.size();
        pci.pInitialData = blob.data();
    }
    if (vk_ok(vkCreatePipelineCache(device_, &pci, nullptr, &pt_pipeline_cache_), "vkCreatePipelineCache(PT)")) {
        pt_cache_loaded_from_disk_ = !blob.empty();
        pt_cache_disk_bytes_ = blob.size();
        if (pt_cache_loaded_from_disk_) {
            NOVA_INFO("RHI", "NOVA PT PSO Cache HIT: {:.2f} MB loaded ({})",
                      static_cast<f64>(pt_cache_disk_bytes_) / (1024.0 * 1024.0), pt_pipeline_cache_path_.string());
        } else {
            NOVA_INFO("RHI", "NOVA PT PSO Cache COLD: will persist to {}", pt_pipeline_cache_path_.string());
        }
    }
}

void VulkanDevice::flush_pipeline_cache(PipelineCacheKind kind) {
    std::lock_guard<std::mutex> lock(pso_mutex_);
    const bool pt = kind == PipelineCacheKind::PathTracing;
    VkPipelineCache cache = pt ? pt_pipeline_cache_ : pipeline_cache_;
    const std::filesystem::path& path = pt ? pt_pipeline_cache_path_ : pipeline_cache_path_;
    const bool loaded = pt ? pt_cache_loaded_from_disk_ : pso_stats_.loaded_from_disk;
    usize& disk_bytes = pt ? pt_cache_disk_bytes_ : pso_stats_.disk_bytes;
    if (!device_ || !cache || path.empty() || pso_stats_.pipelines_compiled == 0) {
        return;
    }
    size_t sz = 0;
    if (vkGetPipelineCacheData(device_, cache, &sz, nullptr) != VK_SUCCESS || sz == 0) {
        return;
    }
    // Never overwrite a warm disk cache with a smaller or identical blob!
    if (loaded && sz <= disk_bytes) {
        return;
    }
    std::vector<u8> blob(sz);
    if (vkGetPipelineCacheData(device_, cache, &sz, blob.data()) != VK_SUCCESS || sz == 0) {
        return;
    }
    if (!save_pso_blob(path, blob.data(), sz, pso_vendor_id_, pso_device_id_, pso_driver_version_, pso_uuid_)) {
        return;
    }
    disk_bytes = sz;
    if (pt) {
        pt_cache_loaded_from_disk_ = true;
    } else {
        pso_stats_.loaded_from_disk = true;
    }
    NOVA_INFO("RHI", "NOVA ZERO-WAIT PSO Cache saved: {:.2f} MB ({})", static_cast<f64>(sz) / (1024.0 * 1024.0),
              pt ? "path tracing" : "main");
}

ShaderHandle VulkanDevice::create_shader(const ShaderDesc& desc) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = desc.spirv.size_bytes();
    ci.pCode = desc.spirv.data();
    Shader s{VK_NULL_HANDLE, desc.stage, desc.entry_point};
    if (!vk_ok(vkCreateShaderModule(device_, &ci, nullptr, &s.module), "vkCreateShaderModule")) {
        return {};
    }
    std::lock_guard<std::mutex> lock(resource_mutex_);
    return {shaders_.add(std::move(s))};
}

bool VulkanDevice::build_graphics_pipeline_raw(const GraphicsPipelineDesc& desc, VkShaderModule vs_mod,
                                               const std::string& vs_entry, VkShaderModule fs_mod,
                                               const std::string& fs_entry, VkShaderModule ts_mod,
                                               const std::string& ts_entry, VkShaderModule ms_mod,
                                               const std::string& ms_entry, VkPipelineCache cache, Pipeline& p) {
    NOVA_VERIFY(desc.push_constant_size <= 128, "push constants are limited to 128 bytes");

    const bool is_mesh = (ms_mod != VK_NULL_HANDLE);
    p = {};
    p.push_constant_size = desc.push_constant_size;
    p.bindings = desc.bindings;
    p.is_mesh = is_mesh;

    const VkShaderStageFlags gfx_stages =
        is_mesh ? (VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT)
                : (VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT);

    std::vector<VkDescriptorSetLayoutBinding> set_bindings;
    std::vector<VkSampler> immutable(desc.bindings.size());
    for (usize i = 0; i < desc.bindings.size(); ++i) {
        const BindingDesc& b = desc.bindings[i];
        VkDescriptorSetLayoutBinding lb{};
        lb.binding = b.binding;
        lb.descriptorCount = 1;
        lb.stageFlags = gfx_stages;
        if (b.type == BindingType::UniformBuffer) {
            lb.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        } else if (b.type == BindingType::StorageBuffer) {
            lb.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        } else if (b.type == BindingType::AccelerationStructure) {
            NOVA_VERIFY(info_.ray_tracing, "acceleration structure binding needs a ray-tracing device");
            lb.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        } else {
            lb.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            immutable[i] = sampler(b.filter);
            lb.pImmutableSamplers = &immutable[i];
        }
        set_bindings.push_back(lb);
    }
    if (!set_bindings.empty()) {
        VkDescriptorSetLayoutCreateInfo sli{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        sli.bindingCount = static_cast<u32>(set_bindings.size());
        sli.pBindings = set_bindings.data();
        if (!vk_ok(vkCreateDescriptorSetLayout(device_, &sli, nullptr, &p.set_layout), "descriptor set layout")) {
            return false;
        }
    }

    VkPushConstantRange range{gfx_stages, 0, desc.push_constant_size};
    VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    lci.setLayoutCount = p.set_layout ? 1 : 0;
    lci.pSetLayouts = &p.set_layout;
    lci.pushConstantRangeCount = desc.push_constant_size ? 1 : 0;
    lci.pPushConstantRanges = &range;
    if (!vk_ok(vkCreatePipelineLayout(device_, &lci, nullptr, &p.layout), "vkCreatePipelineLayout")) {
        if (p.set_layout) vkDestroyDescriptorSetLayout(device_, p.set_layout, nullptr);
        p = {};
        return false;
    }

    std::vector<VkPipelineShaderStageCreateInfo> stages;
    stages.reserve(3);
    if (is_mesh) {
        if (ts_mod != VK_NULL_HANDLE) {
            VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            st.stage = VK_SHADER_STAGE_TASK_BIT_EXT;
            st.module = ts_mod;
            st.pName = ts_entry.c_str();
            stages.push_back(st);
        }
        {
            VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            st.stage = VK_SHADER_STAGE_MESH_BIT_EXT;
            st.module = ms_mod;
            st.pName = ms_entry.c_str();
            stages.push_back(st);
        }
    } else {
        VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        st.stage = VK_SHADER_STAGE_VERTEX_BIT;
        st.module = vs_mod;
        st.pName = vs_entry.c_str();
        stages.push_back(st);
    }
    {
        VkPipelineShaderStageCreateInfo st{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        st.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        st.module = fs_mod;
        st.pName = fs_entry.c_str();
        stages.push_back(st);
    }

    VkVertexInputBindingDescription binding{0, desc.vertex_stride, VK_VERTEX_INPUT_RATE_VERTEX};
    std::vector<VkVertexInputAttributeDescription> attrs;
    for (const auto& a : desc.attributes) {
        VkFormat f = VK_FORMAT_R32G32B32_SFLOAT;
        switch (a.format) {
        case VertexFormat::Float2: f = VK_FORMAT_R32G32_SFLOAT; break;
        case VertexFormat::Float3: f = VK_FORMAT_R32G32B32_SFLOAT; break;
        case VertexFormat::Float4: f = VK_FORMAT_R32G32B32A32_SFLOAT; break;
        }
        attrs.push_back({a.location, 0, f, a.offset});
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = desc.vertex_stride ? 1 : 0;
    vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = static_cast<u32>(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1;
    vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = (desc.wireframe && fill_mode_non_solid_) ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rs.cullMode = desc.cull == CullMode::Back ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    // CCW front faces in world space; the Y flip in math::perspective preserves on-screen winding.
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.lineWidth = 1.0f;
    if (desc.depth_bias) {
        rs.depthBiasEnable = VK_TRUE;
        rs.depthBiasConstantFactor = 1.5f;
        rs.depthBiasSlopeFactor = 2.0f;
    }
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = desc.depth_test;
    ds.depthWriteEnable = desc.depth_test && desc.depth_write;
    switch (desc.depth_compare) {
    case CompareOp::Less: ds.depthCompareOp = VK_COMPARE_OP_LESS; break;
    case CompareOp::LessOrEqual: ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL; break;
    case CompareOp::Equal: ds.depthCompareOp = VK_COMPARE_OP_EQUAL; break;
    case CompareOp::Always: ds.depthCompareOp = VK_COMPARE_OP_ALWAYS; break;
    }
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    if (desc.alpha_blend) {
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    const VkFormat color_format =
        desc.color_format == Format::BackBuffer ? color_format_ : to_vk(desc.color_format);
    const bool has_color = color_format != VK_FORMAT_UNDEFINED;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = has_color ? 1 : 0;
    cb.pAttachments = &blend;
    const std::array<VkDynamicState, 2> dyn_states{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dyn.dynamicStateCount = static_cast<u32>(dyn_states.size());
    dyn.pDynamicStates = dyn_states.data();

    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = has_color ? 1 : 0;
    rendering.pColorAttachmentFormats = &color_format;
    rendering.depthAttachmentFormat = to_vk(desc.depth_format);

    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
                                    use_dynamic_rendering_ ? &rendering : nullptr};
    if (!use_dynamic_rendering_) {
        ci.renderPass = get_or_create_render_pass(
            has_color ? color_format : VK_FORMAT_UNDEFINED, to_vk(desc.depth_format),
            VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE,
            VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE);
        ci.subpass = 0;
    }
    ci.stageCount = static_cast<u32>(stages.size());
    ci.pStages = stages.data();
    ci.pVertexInputState = is_mesh ? nullptr : &vi;
    ci.pInputAssemblyState = is_mesh ? nullptr : &ia;
    ci.pViewportState = &vps;
    ci.pRasterizationState = &rs;
    ci.pMultisampleState = &ms;
    ci.pDepthStencilState = &ds;
    ci.pColorBlendState = &cb;
    ci.pDynamicState = &dyn;
    ci.layout = p.layout;
    if (!vk_ok(vkCreateGraphicsPipelines(device_, cache, 1, &ci, nullptr, &p.pipeline),
               "vkCreateGraphicsPipelines")) {
        vkDestroyPipelineLayout(device_, p.layout, nullptr);
        if (p.set_layout) vkDestroyDescriptorSetLayout(device_, p.set_layout, nullptr);
        p = {};
        return false;
    }
    return true;
}

PipelineHandle VulkanDevice::create_graphics_pipeline(const GraphicsPipelineDesc& desc) {
    VkShaderModule vs_mod = VK_NULL_HANDLE, fs_mod = VK_NULL_HANDLE;
    VkShaderModule ts_mod = VK_NULL_HANDLE, ms_mod = VK_NULL_HANDLE;
    std::string vs_entry, fs_entry, ts_entry, ms_entry;
    {
        std::lock_guard<std::mutex> lock(resource_mutex_);
        Shader* fs = shaders_.get(desc.fragment_shader.id);
        NOVA_VERIFY(fs, "pipeline needs a valid fragment shader");
        fs_mod = fs->module;
        fs_entry = fs->entry;
        if (desc.mesh_shader.valid()) {
            NOVA_VERIFY(info_.mesh_shaders, "mesh shader pipeline requires DeviceInfo::mesh_shaders");
            Shader* ms = shaders_.get(desc.mesh_shader.id);
            NOVA_VERIFY(ms, "pipeline needs a valid mesh shader");
            ms_mod = ms->module;
            ms_entry = ms->entry;
            if (desc.task_shader.valid()) {
                Shader* ts = shaders_.get(desc.task_shader.id);
                NOVA_VERIFY(ts, "pipeline has invalid task shader handle");
                ts_mod = ts->module;
                ts_entry = ts->entry;
            }
        } else {
            Shader* vs = shaders_.get(desc.vertex_shader.id);
            NOVA_VERIFY(vs, "pipeline needs a valid vertex shader");
            vs_mod = vs->module;
            vs_entry = vs->entry;
        }
    }
    const auto t0 = std::chrono::steady_clock::now();
    Pipeline p;
    bool ok = false;
    {
        std::lock_guard<std::mutex> pso_lock(pso_mutex_);
        ok = build_graphics_pipeline_raw(desc, vs_mod, vs_entry, fs_mod, fs_entry, ts_mod, ts_entry, ms_mod, ms_entry,
                                         pipeline_cache_, p);
    }
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!ok) {
        return {};
    }
    pso_stats_.pipelines_compiled++;
    pso_stats_.total_compile_ms += ms;
    std::lock_guard<std::mutex> lock(resource_mutex_);
    return {pipelines_.add(std::move(p))};
}

std::vector<PipelineHandle>
VulkanDevice::create_graphics_pipelines_batch(std::span<const GraphicsPipelineDesc> descs,
                                              PipelineCacheKind kind) {
    std::vector<PipelineHandle> out(descs.size());
    if (descs.empty()) {
        return out;
    }
    if (kind == PipelineCacheKind::Main && (descs.size() <= 2 || info_.software)) {
        for (usize i = 0; i < descs.size(); ++i) {
            out[i] = create_graphics_pipeline(descs[i]);
        }
        return out;
    }

    // Pick the persistent cache this batch belongs to. PT gets its own file so a cold PT set can
    // never evict (or be evicted by) the boot-time RT/raster entries.
    VkPipelineCache batch_cache = pipeline_cache_;
    if (kind == PipelineCacheKind::PathTracing) {
        std::lock_guard<std::mutex> pso_lock(pso_mutex_);
        ensure_pt_pipeline_cache_locked();
        batch_cache = pt_pipeline_cache_;
    }

    // Snapshot shader modules & entry points once under lock so worker threads are 100% lock-free!
    struct ResolvedShaders {
        VkShaderModule vs_mod = VK_NULL_HANDLE;
        std::string vs_entry;
        VkShaderModule fs_mod = VK_NULL_HANDLE;
        std::string fs_entry;
        VkShaderModule ts_mod = VK_NULL_HANDLE;
        std::string ts_entry;
        VkShaderModule ms_mod = VK_NULL_HANDLE;
        std::string ms_entry;
    };
    std::vector<ResolvedShaders> resolved(descs.size());
    {
        std::lock_guard<std::mutex> lock(resource_mutex_);
        for (usize i = 0; i < descs.size(); ++i) {
            Shader* fs = shaders_.get(descs[i].fragment_shader.id);
            NOVA_VERIFY(fs, "pipeline batch needs a valid fragment shader");
            resolved[i].fs_mod = fs->module;
            resolved[i].fs_entry = fs->entry;
            if (descs[i].mesh_shader.valid()) {
                NOVA_VERIFY(info_.mesh_shaders, "mesh shader pipeline batch requires DeviceInfo::mesh_shaders");
                Shader* ms = shaders_.get(descs[i].mesh_shader.id);
                NOVA_VERIFY(ms, "pipeline batch needs a valid mesh shader");
                resolved[i].ms_mod = ms->module;
                resolved[i].ms_entry = ms->entry;
                if (descs[i].task_shader.valid()) {
                    Shader* ts = shaders_.get(descs[i].task_shader.id);
                    NOVA_VERIFY(ts, "pipeline batch has invalid task shader");
                    resolved[i].ts_mod = ts->module;
                    resolved[i].ts_entry = ts->entry;
                }
            } else {
                Shader* vs = shaders_.get(descs[i].vertex_shader.id);
                NOVA_VERIFY(vs, "pipeline batch needs a valid vertex shader");
                resolved[i].vs_mod = vs->module;
                resolved[i].vs_entry = vs->entry;
            }
        }
    }

    // Limit concurrent NVVM compiles to 4 workers (prevents 6+ GB RAM thrashing during cold RT/PT compiles!)
    // and share the single thread-safe master pipeline_cache_ directly (Vulkan spec guarantees vkCreateGraphicsPipelines
    // is thread-safe on VkPipelineCache -> eliminates 12x RAM duplication and 1.8 GB exponential cache bloat!).
    const u32 hw_threads = std::max<u32>(2u, std::thread::hardware_concurrency());
    const u32 worker_count = std::min<u32>({hw_threads, static_cast<u32>(descs.size()), 4u});
    std::vector<Pipeline> built(descs.size());
    std::vector<u8> built_ok(descs.size(), 0);
    std::atomic<usize> next_idx{0};

    const auto t0 = std::chrono::steady_clock::now();
    {
        std::vector<std::thread> workers;
        workers.reserve(worker_count);
        for (u32 w = 0; w < worker_count; ++w) {
            workers.emplace_back([&]() {
                while (!pso_cancel_.load(std::memory_order_relaxed)) {
                    const usize i = next_idx.fetch_add(1, std::memory_order_relaxed);
                    if (i >= descs.size()) break;
                    const auto tp0 = std::chrono::steady_clock::now();
                    built_ok[i] = build_graphics_pipeline_raw(
                        descs[i], resolved[i].vs_mod, resolved[i].vs_entry,
                        resolved[i].fs_mod, resolved[i].fs_entry,
                        resolved[i].ts_mod, resolved[i].ts_entry,
                        resolved[i].ms_mod, resolved[i].ms_entry,
                        batch_cache, built[i]) ? 1u : 0u;
                    const f64 pms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - tp0).count();
                    if (pms > 1500.0) {
                        NOVA_INFO("RHI", "Slow PSO compile: {} took {:.0f} ms", resolved[i].fs_entry, pms);
                    }
                }
            });
        }
        for (auto& t : workers) {
            t.join();
        }
    }
    const f64 ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - t0).count();

    {
        std::lock_guard<std::mutex> pso_lock(pso_mutex_);
        pso_stats_.pipelines_compiled += static_cast<u32>(descs.size());
        pso_stats_.batch_threads = std::max(pso_stats_.batch_threads, worker_count);
        pso_stats_.total_compile_ms += ms;
    }

    {
        std::lock_guard<std::mutex> lock(resource_mutex_);
        for (usize i = 0; i < descs.size(); ++i) {
            if (built_ok[i]) {
                out[i] = {pipelines_.add(std::move(built[i]))};
            }
        }
    }
    const bool cache_hit =
        (kind == PipelineCacheKind::PathTracing) ? pt_cache_loaded_from_disk_ : pso_stats_.loaded_from_disk;
    NOVA_INFO("RHI", "Parallel PSO Forge: {} pipelines in {:.1f} ms across {} threads (cache {}, {})", descs.size(),
              ms, worker_count, cache_hit ? "HIT" : "COLD",
              kind == PipelineCacheKind::PathTracing ? "path tracing" : "main");
    return out;
}


} // namespace nova::rhi::vk_detail
