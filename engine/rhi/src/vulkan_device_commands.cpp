#include "vulkan_device_internal.hpp"

namespace nova::rhi::vk_detail {

// ---------------------------------------------------------------- command list

void VulkanCommandList::begin_render_pass(const RenderPassDesc& desc) {
    NOVA_ASSERT(!in_pass, "render pass already open");
    constexpr VkPipelineStageFlags2 kDepthStages =
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkAccessFlags2 kDepthAccess =
        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    // Attachments are always cleared, so previous contents are discarded (old layout UNDEFINED); the
    // source stages still order this pass after earlier writes and shader reads of the same image.
    constexpr VkPipelineStageFlags2 kPrevUse = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | kDepthStages |
                                               VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;

    std::array<VkImageMemoryBarrier2, 2> barriers{};
    u32 barrier_count = 0;
    pass_textures = {};
    VkExtent2D extent{};

    VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color.loadOp = desc.load_color ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    std::memcpy(color.clearValue.color.float32, desc.clear.color, sizeof(desc.clear.color));
    VkFormat color_fmt = VK_FORMAT_UNDEFINED;
    bool has_color = true;
    if (desc.back_buffer) {
        color.imageView = device_.back_buffer_view();
        color_fmt = device_.back_buffer_format();
        const VkImageLayout old_layout = desc.load_color ? device_.back_buffer_layout : VK_IMAGE_LAYOUT_UNDEFINED;
        const VkAccessFlags2 src_access = desc.load_color ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_NONE;
        const VkAccessFlags2 dst_access = desc.load_color
            ? (VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)
            : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[barrier_count++] = image_barrier(
            device_.back_buffer_image(), VK_IMAGE_ASPECT_COLOR_BIT, old_layout,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kPrevUse, src_access,
            VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, dst_access);
        device_.back_buffer_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        extent = device_.extent();
    } else if (desc.color.valid()) {
        Texture* t = device_.texture(desc.color);
        NOVA_VERIFY(t && !is_depth(t->format), "invalid colour render target");
        color.imageView = t->image.view;
        color_fmt = t->format;
        const VkImageLayout old_layout = desc.load_color ? t->layout : VK_IMAGE_LAYOUT_UNDEFINED;
        const VkAccessFlags2 src_access = desc.load_color ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_NONE;
        const VkAccessFlags2 dst_access = desc.load_color
            ? (VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)
            : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        barriers[barrier_count++] = image_barrier(
            t->image.image, t->aspect, old_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kPrevUse,
            src_access, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, dst_access);
        t->layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        pass_textures[0] = t;
        extent = t->extent;
    } else {
        has_color = false;
    }

    VkFormat depth_fmt = VK_FORMAT_UNDEFINED;
    const VkImageLayout depth_att_layout = device_.use_dynamic_rendering()
                                               ? VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL
                                               : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    depth.imageLayout = depth_att_layout;
    depth.loadOp = desc.load_depth ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth.clearValue.depthStencil = {desc.clear.depth, 0};
    bool has_depth = true;
    if (desc.depth.valid()) {
        Texture* t = device_.texture(desc.depth);
        NOVA_VERIFY(t && is_depth(t->format), "invalid depth render target");
        depth.imageView = t->image.view;
        depth_fmt = t->format;
        depth.storeOp = t->sampled ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        const VkImageLayout old_layout = desc.load_depth ? t->layout : VK_IMAGE_LAYOUT_UNDEFINED;
        const VkPipelineStageFlags2 src_stage = desc.load_depth ? (kPrevUse | kDepthStages) : kPrevUse;
        const VkAccessFlags2 src_access =
            desc.load_depth ? (VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)
                            : VK_ACCESS_2_NONE;
        barriers[barrier_count++] = image_barrier(t->image.image, t->aspect, old_layout,
                                                  depth_att_layout, src_stage,
                                                  src_access, kDepthStages, kDepthAccess);
        t->layout = depth_att_layout;
        pass_textures[1] = t;
        if (!has_color) {
            extent = t->extent;
        }
    } else if (desc.default_depth) {
        depth.imageView = device_.depth().view;
        depth_fmt = VK_FORMAT_D32_SFLOAT;
        depth.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        barriers[barrier_count++] = image_barrier(device_.depth().image, VK_IMAGE_ASPECT_DEPTH_BIT,
                                                  VK_IMAGE_LAYOUT_UNDEFINED, depth_att_layout,
                                                  kDepthStages, kDepthAccess, kDepthStages, kDepthAccess);
        if (!has_color) {
            extent = device_.extent();
        }
    } else {
        has_depth = false;
    }
    NOVA_VERIFY(has_color || has_depth, "render pass needs at least one attachment");
    cmd_barriers(cmd, {barriers.data(), barrier_count});

    if (device_.use_dynamic_rendering()) {
        VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea = {{0, 0}, extent};
        ri.layerCount = 1;
        ri.colorAttachmentCount = has_color ? 1 : 0;
        ri.pColorAttachments = &color;
        ri.pDepthAttachment = has_depth ? &depth : nullptr;
        vkCmdBeginRendering(cmd, &ri);
    } else {
        VkRenderPass rp = device_.get_or_create_render_pass(
            has_color ? color_fmt : VK_FORMAT_UNDEFINED,
            has_depth ? depth_fmt : VK_FORMAT_UNDEFINED,
            color.loadOp, color.storeOp, depth.loadOp, depth.storeOp);
        VkFramebuffer fb = device_.create_frame_framebuffer(
            rp, has_color ? color.imageView : VK_NULL_HANDLE,
            has_depth ? depth.imageView : VK_NULL_HANDLE, extent);
        std::array<VkClearValue, 2> clears{};
        u32 clear_count = 0;
        if (has_color) clears[clear_count++] = color.clearValue;
        if (has_depth) clears[clear_count++] = depth.clearValue;
        VkRenderPassBeginInfo rpbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rpbi.renderPass = rp;
        rpbi.framebuffer = fb;
        rpbi.renderArea = {{0, 0}, extent};
        rpbi.clearValueCount = clear_count;
        rpbi.pClearValues = clears.data();
        vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
    }

    const VkViewport viewport{0, 0, static_cast<f32>(extent.width), static_cast<f32>(extent.height), 0, 1};
    const VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    in_pass = true;
}

void VulkanCommandList::set_viewport(f32 x, f32 y, f32 width, f32 height) {
    NOVA_ASSERT(in_pass, "set_viewport requires an open render pass");
    const VkViewport viewport{x, y, std::max(1.0f, width), std::max(1.0f, height), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
}

void VulkanCommandList::set_scissor(i32 x, i32 y, u32 width, u32 height) {
    NOVA_ASSERT(in_pass, "set_scissor requires an open render pass");
    const VkRect2D scissor{{std::max(0, x), std::max(0, y)}, {width, height}};
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

void VulkanCommandList::end_render_pass() {
    NOVA_ASSERT(in_pass, "no render pass open");
    if (device_.use_dynamic_rendering()) {
        vkCmdEndRendering(cmd);
    } else {
        vkCmdEndRenderPass(cmd);
    }
    in_pass = false;

    // Make sampled render targets readable by later passes.
    std::array<VkImageMemoryBarrier2, 2> barriers{};
    u32 count = 0;
    for (Texture* t : pass_textures) {
        if (!t || !t->sampled) {
            continue;
        }
        const bool d = is_depth(t->format);
        barriers[count++] = image_barrier(
            t->image.image, t->aspect, t->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            d ? VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            d ? VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        t->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    if (count > 0) {
        cmd_barriers(cmd, {barriers.data(), count});
    }
    pass_textures = {};
}

void VulkanCommandList::bind_resources(std::span<const ResourceBinding> resources) {
    NOVA_VERIFY(bound && bound->set_layout, "bound pipeline has no resource bindings");
    VkDescriptorSet set = device_.allocate_frame_descriptor_set(bound->set_layout);

    std::vector<VkWriteDescriptorSet> writes;
    std::vector<VkDescriptorBufferInfo> buffer_infos;
    std::vector<VkDescriptorImageInfo> image_infos;
    std::vector<VkWriteDescriptorSetAccelerationStructureKHR> as_infos;
    std::vector<VkAccelerationStructureKHR> as_handles;
    buffer_infos.reserve(resources.size());
    image_infos.reserve(resources.size());
    as_infos.reserve(resources.size());
    as_handles.reserve(resources.size());
    for (const ResourceBinding& r : resources) {
        const auto it = std::ranges::find_if(bound->bindings, [&](const BindingDesc& b) { return b.binding == r.binding; });
        NOVA_VERIFY(it != bound->bindings.end(), "binding not declared by the pipeline");
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = r.binding;
        w.descriptorCount = 1;
        if (it->type == BindingType::UniformBuffer || it->type == BindingType::StorageBuffer) {
            Buffer* b = device_.buffer(r.buffer);
            NOVA_VERIFY(b, "invalid uniform/storage buffer");
            buffer_infos.push_back({b->buffer, 0, b->size});
            w.descriptorType = it->type == BindingType::UniformBuffer ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER
                                                                      : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w.pBufferInfo = &buffer_infos.back();
        } else if (it->type == BindingType::AccelerationStructure) {
            Accel* a = device_.tlas(r.tlas);
            NOVA_VERIFY(a, "invalid TLAS handle");
            as_handles.push_back(a->handle);
            VkWriteDescriptorSetAccelerationStructureKHR asw{
                VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
            asw.accelerationStructureCount = 1;
            asw.pAccelerationStructures = &as_handles.back();
            as_infos.push_back(asw);
            w.pNext = &as_infos.back();
            w.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        } else if (it->type == BindingType::StorageImage) {
            Texture* t = device_.texture(r.texture);
            NOVA_VERIFY(t && t->image.image, "invalid storage image handle");
            if (t->layout != VK_IMAGE_LAYOUT_GENERAL) {
                NOVA_ASSERT(!in_pass, "storage image layout transition requires outside render pass");
                const VkImageMemoryBarrier2 b = image_barrier(
                    t->image.image, t->aspect, t->layout, VK_IMAGE_LAYOUT_GENERAL,
                    VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                    VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT);
                cmd_barriers(cmd, {&b, 1});
                t->layout = VK_IMAGE_LAYOUT_GENERAL;
            }
            image_infos.push_back({VK_NULL_HANDLE, t->image.view, VK_IMAGE_LAYOUT_GENERAL});
            w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w.pImageInfo = &image_infos.back();
        } else {
            Texture* t = device_.texture(r.texture);
            NOVA_VERIFY(t && (t->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL || t->layout == VK_IMAGE_LAYOUT_GENERAL),
                        "texture must be written by an earlier pass before it is sampled");
            image_infos.push_back({VK_NULL_HANDLE, t->image.view, t->layout});
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &image_infos.back();
        }
        writes.push_back(w);
    }
    vkUpdateDescriptorSets(device_.vk_device(), static_cast<u32>(writes.size()), writes.data(), 0, nullptr);
    vkCmdBindDescriptorSets(cmd, bound->is_compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS,
                            bound->layout, 0, 1, &set, 0, nullptr);
}

void VulkanCommandList::bind_pipeline(PipelineHandle handle) {
    bound = device_.pipeline(handle);
    NOVA_VERIFY(bound, "invalid pipeline handle");
    vkCmdBindPipeline(cmd, bound->is_compute ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS,
                      bound->pipeline);
    if (bound->uses_bindless && bound->is_compute) {
        VkDescriptorSet bs = device_.bindless_set();
        if (bs != VK_NULL_HANDLE) {
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bound->layout, 1, 1, &bs, 0, nullptr);
        }
    }
}

void VulkanCommandList::bind_vertex_buffer(BufferHandle handle, usize offset) {
    Buffer* b = device_.buffer(handle);
    NOVA_VERIFY(b, "invalid vertex buffer handle");
    const VkDeviceSize off = offset;
    vkCmdBindVertexBuffers(cmd, 0, 1, &b->buffer, &off);
}

void VulkanCommandList::bind_index_buffer(BufferHandle handle, usize offset) {
    Buffer* b = device_.buffer(handle);
    NOVA_VERIFY(b, "invalid index buffer handle");
    vkCmdBindIndexBuffer(cmd, b->buffer, offset, VK_INDEX_TYPE_UINT32);
}

void VulkanCommandList::push_constants(const void* data, u32 size) {
    NOVA_VERIFY(bound && size <= bound->push_constant_size, "push constants exceed the pipeline's range");
    const VkShaderStageFlags stages =
        bound->is_compute ? VK_SHADER_STAGE_COMPUTE_BIT
        : (bound->is_mesh ? (VK_SHADER_STAGE_TASK_BIT_EXT | VK_SHADER_STAGE_MESH_BIT_EXT | VK_SHADER_STAGE_FRAGMENT_BIT)
                          : (VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT));
    vkCmdPushConstants(cmd, bound->layout, stages, 0, size, data);
}

void VulkanCommandList::dispatch(u32 group_count_x, u32 group_count_y, u32 group_count_z) {
    NOVA_ASSERT(!in_pass, "dispatch inside a render pass");
    NOVA_VERIFY(bound && bound->is_compute, "dispatch requires a bound compute pipeline");
    vkCmdDispatch(cmd, group_count_x, group_count_y, group_count_z);
}

void VulkanCommandList::dispatch_indirect(BufferHandle buffer, usize offset) {
    NOVA_ASSERT(!in_pass, "dispatch_indirect inside a render pass");
    NOVA_VERIFY(bound && bound->is_compute, "dispatch_indirect requires a bound compute pipeline");
    Buffer* b = device_.buffer(buffer);
    NOVA_VERIFY(b, "invalid indirect dispatch buffer handle");
    vkCmdDispatchIndirect(cmd, b->buffer, offset);
}

void VulkanCommandList::compute_barrier() {
    NOVA_ASSERT(!in_pass, "compute_barrier inside a render pass");
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                       VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
                       VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT; // compute-written vertex buffers (GPU cloth)
    VkPipelineStageFlags dst_stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                      VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                                      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                                      VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
    if (device_.info().mesh_shaders) {
        dst_stages |= VK_PIPELINE_STAGE_TASK_SHADER_BIT_EXT | VK_PIPELINE_STAGE_MESH_SHADER_BIT_EXT;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, dst_stages, 0, 1, &mb, 0, nullptr, 0, nullptr);
}

void VulkanCommandList::draw(u32 vertex_count, u32 first_vertex) {
    vkCmdDraw(cmd, vertex_count, 1, first_vertex, 0);
}

void VulkanCommandList::draw_indexed(u32 index_count, u32 first_index, i32 vertex_offset) {
    vkCmdDrawIndexed(cmd, index_count, 1, first_index, vertex_offset, 0);
}

void VulkanCommandList::draw_indexed_indirect(BufferHandle handle, usize offset, u32 draw_count, u32 stride) {
    if (draw_count == 0) {
        return;
    }
    Buffer* b = device_.buffer(handle);
    NOVA_VERIFY(b && offset <= b->size, "invalid indirect buffer handle");
    if (device_.multi_draw_indirect()) {
        vkCmdDrawIndexedIndirect(cmd, b->buffer, offset, draw_count, stride);
    } else {
        for (u32 i = 0; i < draw_count; ++i) {
            vkCmdDrawIndexedIndirect(cmd, b->buffer, offset + static_cast<usize>(i) * stride, 1, stride);
        }
    }
}

void VulkanCommandList::draw_mesh_tasks(u32 group_count_x, u32 group_count_y, u32 group_count_z) {
    if (group_count_x == 0 || group_count_y == 0 || group_count_z == 0) {
        return;
    }
    NOVA_VERIFY(bound && bound->is_mesh, "draw_mesh_tasks requires a bound mesh shader pipeline");
    vkCmdDrawMeshTasksEXT(cmd, group_count_x, group_count_y, group_count_z);
}

void VulkanCommandList::draw_mesh_tasks_indirect(BufferHandle buffer, usize offset, u32 draw_count, u32 stride) {
    if (draw_count == 0) {
        return;
    }
    NOVA_VERIFY(bound && bound->is_mesh, "draw_mesh_tasks_indirect requires a bound mesh shader pipeline");
    Buffer* b = device_.buffer(buffer);
    NOVA_VERIFY(b, "invalid mesh task indirect buffer handle");
    vkCmdDrawMeshTasksIndirectEXT(cmd, b->buffer, offset, draw_count, stride);
}

void VulkanCommandList::begin_pass_timer(const char* name) {
    NOVA_ASSERT(!in_pass, "pass timer must be started outside a render pass");
    device_.begin_pass_timer_cmd(cmd, name);
}

void VulkanCommandList::end_pass_timer() {
    NOVA_ASSERT(!in_pass, "pass timer must be ended outside a render pass");
    device_.end_pass_timer_cmd(cmd);
}

bool VulkanCommandList::evaluate_dlss(const DlssEvalDesc& desc) {
    NOVA_ASSERT(!in_pass, "evaluate_dlss must be called outside a render pass");
    return device_.evaluate_dlss_cmd(cmd, desc);
}

bool VulkanCommandList::evaluate_dlss_rr(const DlssRREvalDesc& desc) {
    NOVA_ASSERT(!in_pass, "evaluate_dlss_rr must be called outside a render pass");
    return device_.evaluate_dlss_rr_cmd(cmd, desc);
}


void VulkanCommandList::copy_texture_to_readback(TextureHandle texture, u32 slot) {
    NOVA_ASSERT(!in_pass, "copy_texture_to_readback must be called outside a render pass");
    device_.copy_texture_to_readback_cmd(cmd, texture, slot);
}


} // namespace nova::rhi::vk_detail
