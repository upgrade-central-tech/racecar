#include "imm_submit.hpp"

#include "../gpu/create.hpp"
#include "../log.hpp"

namespace racecar::engine {

void immediate_submit(
    const ImmediateSubmit& immediate_submit,
    std::function<void( VkCommandBuffer command_buffer )>&& function
)
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    gpu::check(
        vkResetFences( vulkan.device, 1, &immediate_submit.fence ),
        "Failed to reset immediate fence"
    );
    gpu::check(
        vkResetCommandBuffer( immediate_submit.cmd_buf, 0 ),
        "Failed to reset immediate command buffer"
    );

    VkCommandBufferBeginInfo command_buffer_begin_info = gpu::create::command_buffer_begin_info(
        VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
    );
    VkCommandBuffer command_buffer = immediate_submit.cmd_buf;

    gpu::check(
        vkBeginCommandBuffer( command_buffer, &command_buffer_begin_info ),
        "Failed to begin command buffer"
    );

    function( command_buffer );

    gpu::check( vkEndCommandBuffer( command_buffer ), "Failed to end command buffer" );

    VkCommandBufferSubmitInfo command_buffer_submit_info = gpu::create::command_buffer_submit_info(
        command_buffer
    );
    VkSubmitInfo2 submit = gpu::create::submit_info(
        &command_buffer_submit_info,
        nullptr,
        nullptr
    );

    gpu::check(
        vkQueueSubmit2( vulkan.graphics_queue, 1, &submit, immediate_submit.fence ),
        "Failed to submit immediate command to the queue"
    );
    gpu::check(
        vkWaitForFences(
            vulkan.device,
            1,
            &immediate_submit.fence,
            true,
            std::numeric_limits<uint64_t>::max( )
        ),
        "Failed to wait for immediate fence following queue submit"
    );
};

void create_immediate_commands( ImmediateSubmit& immediate_submit )
{
    gpu::Common& vulkan = gpu::Common::GetMut( );
    VkCommandPoolCreateInfo command_pool_info = gpu::create::command_pool_info(
        vulkan.graphics_queue_family,
        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT
    );
    gpu::check(
        vkCreateCommandPool(
            vulkan.device,
            &command_pool_info,
            nullptr,
            &immediate_submit.cmd_pool
        ),
        "Failed to create immediate command pool"
    );
    vulkan.destructor_stack.push( vulkan.device, immediate_submit.cmd_pool, vkDestroyCommandPool );

    log::info( "[engine] Created immediate command pool" );

    VkCommandBufferAllocateInfo
        command_buffer_allocate_info = gpu::create::command_buffer_allocate_info(
            immediate_submit.cmd_pool,
            1
        );
    gpu::check(
        vkAllocateCommandBuffers(
            vulkan.device,
            &command_buffer_allocate_info,
            &immediate_submit.cmd_buf
        ),
        "Failed to allocate immediate command buffer"
    );
    vulkan.destructor_stack.push_free_cmd_bufs(
        vulkan.device,
        immediate_submit.cmd_pool,
        { immediate_submit.cmd_buf }
    );

    log::info( "[engine] Created immediate command buffer" );
};

void create_immediate_sync_structures( ImmediateSubmit& immediate_submit )
{
    gpu::Common& vulkan = gpu::Common::GetMut( );
    VkFenceCreateInfo fence_info = gpu::create::fence_info( VK_FENCE_CREATE_SIGNALED_BIT );

    gpu::check(
        vkCreateFence( vulkan.device, &fence_info, nullptr, &immediate_submit.fence ),
        "Failed to create immediate fence"
    );

    vulkan.destructor_stack.push( vulkan.device, immediate_submit.fence, vkDestroyFence );
};

} // namespace racecar::engine
