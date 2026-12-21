#pragma once

#include "common.hpp"
#include "resource_state.hpp"
#include "vma.hpp"

namespace racecar::gpu {

struct AllocatedBuffer {
    VkBuffer handle = nullptr;
    VmaAllocation allocation = nullptr;
    VmaAllocationInfo info = { };

    ResourceState resource_state;

    // noncopyable
    AllocatedBuffer( ) = default;

    AllocatedBuffer( const AllocatedBuffer& ) = delete;
    AllocatedBuffer& operator=( const AllocatedBuffer& ) = delete;

    AllocatedBuffer( AllocatedBuffer&& ) = default;
    AllocatedBuffer& operator=( AllocatedBuffer&& ) = default;
};

AllocatedBuffer
create_buffer( size_t alloc_size, VkBufferUsageFlags usage_flags, VmaMemoryUsage memory_usage );

} // namespace racecar::gpu
