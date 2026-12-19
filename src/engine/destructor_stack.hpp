#pragma once

#include "../gpu/vma.hpp"

#include <volk.h>

#include <functional>
#include <stack>

namespace racecar::gpu::mem {

struct AllocatedBuffer;

} // namespace racecar::gpu::mem

struct DestructorStack {
    std::stack<std::function<void( )>> destructors;

    template <typename T>
    void push(
        VkDevice device,
        T handle,
        void( VKAPI_PTR* destroy_func )( VkDevice, T, const VkAllocationCallbacks* )
    )
    {
        if ( handle != VK_NULL_HANDLE ) {
            // Push a lambda function that captures the device, handle, and destroy_func
            destructors.push( [=]( ) { destroy_func( device, handle, nullptr ); } );
        }
    }

    void push_free_cmd_bufs(
        VkDevice device, VkCommandPool pool, const std::vector<VkCommandBuffer>& buffers
    );

    void
    push_free_vmabuffer( const VmaAllocator allocator, racecar::gpu::mem::AllocatedBuffer buffer );

    void
    push_free_vmaimage( const VmaAllocator allocator, VkImage image, VmaAllocation allocation );

    void execute_cleanup( );
};
