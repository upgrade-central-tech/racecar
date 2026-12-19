#pragma once

#include "common.hpp"
#include "vma.hpp"

namespace racecar::gpu {

struct AllocatedBuffer {
    VkBuffer handle = nullptr;
    VmaAllocation allocation = nullptr;
    VmaAllocationInfo info = { };
};

AllocatedBuffer
create_buffer( size_t alloc_size, VkBufferUsageFlags usage_flags, VmaMemoryUsage memory_usage );

} // namespace racecar::gpu
