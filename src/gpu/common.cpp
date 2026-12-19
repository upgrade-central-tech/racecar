#include "common.hpp"

#include "../exception.hpp"
#include "../log.hpp"
#include "create.hpp"

#include <SDL3/SDL_vulkan.h>

#include <array>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <vector>

VULKAN_HPP_DEFAULT_DISPATCH_LOADER_DYNAMIC_STORAGE

namespace racecar::gpu {

namespace {

#if RACECAR_DEBUG
VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT message_severity,
    VkDebugUtilsMessageTypeFlagsEXT message_type,
    const VkDebugUtilsMessengerCallbackDataEXT* callback_data,
    void*
)
{
    std::string message = std::format(
        "\n[{}: {}]",
        vkb::to_string_message_severity( message_severity ),
        vkb::to_string_message_type( message_type )
    );

    if ( message_type & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT &&
         callback_data->pMessageIdName != nullptr ) {
        message += std::format( " - {}", callback_data->pMessageIdName );
    }

    for ( uint32_t i = 0; i < callback_data->cmdBufLabelCount; ++i ) {
        const char* label_name = callback_data->pCmdBufLabels[i].pLabelName;
        message += std::format( "\n[LABEL: {}]", label_name != nullptr ? label_name : "" );
    }

    message += std::format( "\n{}\n", callback_data->pMessage );

    std::fputs( message.c_str( ), stdout );

    return VK_FALSE;
}
#endif

vkb::Instance create_instance( )
{
    vkb::Result<vkb::SystemInfo> system_info_ret = vkb::SystemInfo::get_system_info( );

    if ( !system_info_ret ) {
        throw Exception( "[vkb] Unable to get system info" );
    }

    vkb::SystemInfo& system_info = system_info_ret.value( );
    auto handler = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        SDL_Vulkan_GetVkGetInstanceProcAddr( )
    );

    if ( !handler ) {
        throw Exception( "[SDL] Could not get vkGetInstanceProcAddr: {}", SDL_GetError( ) );
    }

    volkInitializeCustom( handler );
    VULKAN_HPP_DEFAULT_DISPATCHER.init( handler );

    vkb::InstanceBuilder instance_builder;
    instance_builder.set_app_name( "RACECAR" )
        .set_app_version( 1, 0, 0 )
        .require_api_version( 1, 4 );

#if RACECAR_DEBUG
    if ( system_info.validation_layers_available ) {
        log::info( "[Vulkan] Enabling validation layers" );
        instance_builder.enable_validation_layers( )
            .set_debug_callback( debug_callback )
            .add_validation_feature_enable(
                VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
            );
    }
#endif

    uint32_t extension_count = 0;
    const char* const* inst_extensions = SDL_Vulkan_GetInstanceExtensions( &extension_count );

    if ( !inst_extensions ) {
        throw Exception(
            "[SDL] Could not get necessary Vulkan instance extensions: {}",
            SDL_GetError( )
        );
    }

    std::vector<std::string_view> extensions;

    for ( uint32_t i = 0; i < extension_count; ++i ) {
        const char* extension = inst_extensions[i];
        extensions.push_back( extension );

        if ( system_info.is_extension_available( extension ) ) {
            instance_builder.enable_extension( extension );
        } else {
            throw Exception(
                "[vkb] Necessary Vulkan instance extension not available: {}",
                extension
            );
        }
    }

    {
        std::string message = "[Vulkan] Enabling necessary instance extensions: ";

        bool first = true;
        for ( std::string_view extension : extensions ) {
            if ( !first ) {
                message += ", ";
            }

            message += std::string( extension );
            first = false;
        }

        log::info( "{}", message );
    }

    vkb::Result<vkb::Instance> instance_ret = instance_builder.build( );

    if ( !instance_ret ) {
        throw Exception(
            "[vkb] Failed to create Vulkan instance. Error: {}",
            instance_ret.error( ).message( )
        );
    }

    return instance_ret.value( );
}

#if RACECAR_RAY_TRACING
constexpr std::array<const char*, 4> RAY_TRACING_EXTENSIONS = {
    VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
    VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME,
    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
    VK_KHR_RAY_QUERY_EXTENSION_NAME,
};

std::vector<std::string> get_missing_ray_tracing_support( VkPhysicalDevice physical_device )
{
    uint32_t extension_count = 0;
    vkEnumerateDeviceExtensionProperties( physical_device, nullptr, &extension_count, nullptr );
    std::vector<VkExtensionProperties> extensions( extension_count );
    vkEnumerateDeviceExtensionProperties(
        physical_device,
        nullptr,
        &extension_count,
        extensions.data( )
    );

    std::vector<std::string> missing;
    for ( const char* required : RAY_TRACING_EXTENSIONS ) {
        bool found = false;
        for ( const VkExtensionProperties& extension : extensions ) {
            if ( std::strcmp( extension.extensionName, required ) == 0 ) {
                found = true;
                break;
            }
        }

        if ( !found ) {
            missing.emplace_back( required );
        }
    }

    if ( !missing.empty( ) ) {
        return missing;
    }

    VkPhysicalDeviceRayQueryFeaturesKHR ray_query_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
        .pNext = nullptr,
    };
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt_pipeline_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .pNext = &ray_query_features,
    };
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = &rt_pipeline_features,
    };
    VkPhysicalDeviceFeatures2 features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &as_features,
    };
    vkGetPhysicalDeviceFeatures2( physical_device, &features );

    if ( !as_features.accelerationStructure ) {
        missing.emplace_back( "accelerationStructure" );
    }
    if ( !as_features.accelerationStructureCaptureReplay ) {
        missing.emplace_back( "accelerationStructureCaptureReplay" );
    }
    if ( !rt_pipeline_features.rayTracingPipeline ) {
        missing.emplace_back( "rayTracingPipeline" );
    }
    if ( !ray_query_features.rayQuery ) {
        missing.emplace_back( "rayQuery" );
    }

    return missing;
}

void check_ray_tracing_support( VkInstance instance )
{
    uint32_t device_count = 0;
    vkEnumeratePhysicalDevices( instance, &device_count, nullptr );
    std::vector<VkPhysicalDevice> physical_devices( device_count );
    vkEnumeratePhysicalDevices( instance, &device_count, physical_devices.data( ) );

    bool any_supported = false;
    for ( VkPhysicalDevice physical_device : physical_devices ) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties( physical_device, &properties );

        std::vector<std::string> missing = get_missing_ray_tracing_support( physical_device );
        if ( missing.empty( ) ) {
            any_supported = true;
            log::info( "[Vulkan] Ray tracing supported on \"{}\"", properties.deviceName );
            continue;
        }

        std::string missing_list;
        for ( const std::string& name : missing ) {
            if ( !missing_list.empty( ) ) {
                missing_list += ", ";
            }
            missing_list += name;
        }

        log::warn(
            "[Vulkan] Ray tracing not supported on \"{}\" (missing: {})",
            properties.deviceName,
            missing_list
        );
    }

    if ( !any_supported ) {
        throw Exception(
            "[Vulkan] No GPU supports ray tracing, but RACECAR was built with "
            "RACECAR_ENABLE_RAY_TRACING=ON. Reconfigure with -DRACECAR_ENABLE_RAY_TRACING=OFF "
            "to run without it."
        );
    }
}
#endif // RACECAR_RAY_TRACING

/// Picks a physical device with a preference for a discrete GPU, and then creates a logical
/// device with one queue enabled from each available queue family.
vkb::Device pick_and_create_device( )
{
    const gpu::Common& vulkan = gpu::Common::GetConst( );
    vkb::PhysicalDeviceSelector phys_selector( vulkan.instance, vulkan.surface );

#if RACECAR_RAY_TRACING
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_features {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR,
        .pNext = nullptr,
        .accelerationStructure = VK_TRUE,
        .accelerationStructureCaptureReplay = VK_TRUE,
    };

    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt_pipeline_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR,
        .pNext = nullptr,
        .rayTracingPipeline = VK_TRUE, // Explicitly enable ray tracing pipelines
    };

    VkPhysicalDeviceRayQueryFeaturesKHR ray_query_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR,
        .rayQuery = VK_TRUE,
    };

    check_ray_tracing_support( vulkan.instance );
    log::info( "[Vulkan] Enabling ray tracing" );
#else
    log::info( "[Vulkan] Ray tracing disabled (built with RACECAR_ENABLE_RAY_TRACING=OFF)" );
#endif // RACECAR_RAY_TRACING

    VkPhysicalDeviceComputeShaderDerivativesFeaturesKHR compute_derivatives_features = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_KHR,
        .pNext = nullptr,
        .computeDerivativeGroupQuads = VK_TRUE,
        .computeDerivativeGroupLinear = VK_FALSE,
    };

    VkPhysicalDeviceVulkan11Features required_features_11 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
        .shaderDrawParameters = VK_TRUE,
    };

    VkPhysicalDeviceVulkan12Features required_features_12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .shaderFloat16 = VK_TRUE,
        .runtimeDescriptorArray = VK_TRUE,
        .bufferDeviceAddress = VK_TRUE,
    };

    VkPhysicalDeviceVulkan13Features required_features_13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
#if RACECAR_RAY_TRACING
        .pNext = &rt_pipeline_features,
#endif // RACECAR_RAY_TRACING
        .synchronization2 = VK_TRUE,
        .dynamicRendering = VK_TRUE,
    };

    VkPhysicalDeviceFeatures required_features = {
        .tessellationShader = VK_TRUE,
#if RACECAR_DEV
        .fillModeNonSolid = VK_TRUE,
#endif
        .shaderInt16 = VK_TRUE,
    };

    vkb::Result<vkb::PhysicalDevice> phys_selector_ret =
        phys_selector.prefer_gpu_device_type( vkb::PreferredDeviceType::discrete )
            .allow_any_gpu_device_type( false )
            .set_minimum_version( 1, 3 )
            .add_required_extension( VK_KHR_SWAPCHAIN_EXTENSION_NAME )
            .add_required_extension( VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME )
#if RACECAR_RAY_TRACING
            .add_required_extension( VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME )
            .add_required_extension( VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME )
            .add_required_extension( VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME )
            .add_required_extension( VK_KHR_RAY_QUERY_EXTENSION_NAME )
#endif // RACECAR_RAY_TRACING
            .add_required_extension( VK_KHR_COMPUTE_SHADER_DERIVATIVES_EXTENSION_NAME )
#if RACECAR_RAY_TRACING
            .add_required_extension_features( as_features )
            .add_required_extension_features( rt_pipeline_features )
            .add_required_extension_features( ray_query_features )
#endif // RACECAR_RAY_TRACING
            .add_required_extension_features( compute_derivatives_features )
            .set_required_features_13( required_features_13 )
            .set_required_features_12( required_features_12 )
            .set_required_features_11( required_features_11 )
            .set_required_features( required_features )
            .select( );

    if ( !phys_selector_ret ) {
        auto phys_device_error = static_cast<vkb::PhysicalDeviceError>(
            phys_selector_ret.error( ).value( )
        );

        // Handle no physical devices separately
        switch ( phys_device_error ) {
        case vkb::PhysicalDeviceError::no_physical_devices_found:
            throw Exception( "[vkb] No physical devices found" );

        default:
            throw Exception(
                "[vkb] Physical device selection failed because: {}",
                vkb::to_string( phys_device_error )
            );
        }
    }

    vkb::PhysicalDevice& phys_device = phys_selector_ret.value( );
    const std::string& phys_name = phys_device.name;
    vkb::DeviceBuilder device_builder( phys_device );
    vkb::Result<vkb::Device> device_ret = device_builder.build( );

    if ( !device_ret ) {
        throw Exception(
            "[vkb] Failed to create VkDevice from VkPhysicalDevice named \"{}\"",
            phys_name
        );
    }

    vkb::Device& device = device_ret.value( );

    if ( !device.get_queue( vkb::QueueType::graphics ) ) {
        throw Exception(
            "[vkb] VkDevice created from physical device \"{}\" does not have a graphics queue",
            phys_name
        );
    }

    if ( !device.get_queue( vkb::QueueType::present ) ) {
        throw Exception(
            "[vkb] VkDevice created from physical device \"{}\" does not have a present queue",
            phys_name
        );
    }

    log::info( "[Vulkan] Selected physical device: {}", phys_name );

    return device;
}

void initialize_vmaallocator( )
{
    gpu::Common& vulkan = gpu::Common::GetMut( );
    VmaAllocatorCreateInfo allocator_info = {
        .flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
        .physicalDevice = vulkan.device.physical_device,
        .device = vulkan.device,
        .instance = vulkan.instance,
        .vulkanApiVersion = VK_API_VERSION_1_4,
    };

    VmaVulkanFunctions vulkan_functions = {
        .vkGetInstanceProcAddr = vkGetInstanceProcAddr,
        .vkGetDeviceProcAddr = vkGetDeviceProcAddr,
    };

    allocator_info.pVulkanFunctions = &vulkan_functions;

    check(
        vmaCreateAllocator( &allocator_info, &vulkan.allocator ),
        "[VMA] Failed to create global VMA allocator"
    );
}

} // namespace

Common& Common::GetMut( )
{
    static Common instance;
    return instance;
}

const Common& Common::GetConst( ) { return GetMut( ); }

void initialize( SDL_Window* window )
{
    Common& vulkan = Common::GetMut( );

    try {
        vulkan.instance = create_instance( );
        volkLoadInstance( vulkan.instance );
        VULKAN_HPP_DEFAULT_DISPATCHER.init( vk::Instance( vulkan.instance ) );

        if ( !SDL_Vulkan_CreateSurface( window, vulkan.instance, nullptr, &vulkan.surface ) ) {
            throw Exception( "[SDL] Could not create Vulkan surface: {}", SDL_GetError( ) );
        }

        vulkan.device = pick_and_create_device( );
        VULKAN_HPP_DEFAULT_DISPATCHER.init( vk::Device( vulkan.device ) );
        initialize_vmaallocator( );

        {
            vkb::Result<VkQueue> gfx_queue_res = vulkan.device.get_queue(
                vkb::QueueType::graphics
            );

            if ( !gfx_queue_res ) {
                throw Exception(
                    "[vkb] Failed to get graphics queue: {}",
                    gfx_queue_res.error( ).message( )
                );
            }

            vulkan.graphics_queue = std::move( gfx_queue_res.value( ) );
        }

        {
            vkb::Result<uint32_t> gfx_queue_family_res = vulkan.device.get_queue_index(
                vkb::QueueType::graphics
            );

            if ( !gfx_queue_family_res ) {
                throw Exception(
                    "[vkb] Failed to get graphics queue family: {}",
                    gfx_queue_family_res.error( ).message( )
                );
            }

            vulkan.graphics_queue_family = gfx_queue_family_res.value( );
        }

        // Used by a lot of stuff
        {
            VkSamplerCreateInfo linear_sampler_info = gpu::create::sampler_info(
                VK_FILTER_LINEAR,
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
            );
            gpu::check(
                vkCreateSampler(
                    vulkan.device,
                    &linear_sampler_info,
                    nullptr,
                    &vulkan.global_samplers.linear_sampler
                ),
                "Failed to create global linear sampler"
            );
            vulkan.destructor_stack
                .push( vulkan.device, vulkan.global_samplers.linear_sampler, vkDestroySampler );

            VkSamplerCreateInfo nearest_sampler_info = gpu::create::sampler_info(
                VK_FILTER_NEAREST,
                VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
            );
            gpu::check(
                vkCreateSampler(
                    vulkan.device,
                    &nearest_sampler_info,
                    nullptr,
                    &vulkan.global_samplers.nearest_sampler
                ),
                "Failed to create global nearest sampler"
            );
            vulkan.destructor_stack
                .push( vulkan.device, vulkan.global_samplers.nearest_sampler, vkDestroySampler );

            VkSamplerCreateInfo linear_repeat_sampler_info = gpu::create::sampler_info(
                VK_FILTER_LINEAR,
                VK_SAMPLER_ADDRESS_MODE_REPEAT
            );
            gpu::check(
                vkCreateSampler(
                    vulkan.device,
                    &linear_repeat_sampler_info,
                    nullptr,
                    &vulkan.global_samplers.linear_repeat_sampler
                ),
                "Failed to create global linear repeat sampler"
            );
            vulkan.destructor_stack.push(
                vulkan.device,
                vulkan.global_samplers.linear_repeat_sampler,
                vkDestroySampler
            );
        }
#if RACECAR_RAY_TRACING
        vulkan.ray_tracing_properties = rt::query_rt_properties( vulkan.device.physical_device );
#endif // RACECAR_RAY_TRACING
    } catch ( const Exception& ex ) {
        log::error( "[vk] {}", ex.what( ) );
        throw Exception( "[Vulkan] Failed to initialize" );
    }

    log::info( "[Vulkan] Initialized!" );
}

void free( )
{
    Common& vulkan = Common::GetMut( );

    vmaDestroyAllocator( vulkan.allocator );
    vkb::destroy_device( vulkan.device );
    SDL_Vulkan_DestroySurface( vulkan.instance, vulkan.surface, nullptr );
    vkb::destroy_instance( vulkan.instance );
}

} // namespace racecar::gpu
