/* SPDX-License-Identifier: Zlib
 * ClanBomber's SDL2 subset on static RADV. SDL2 command drains collect an
 * owned frame. One checked graphics fence retires its resources after present.
 */
#include "SDL_internal.h"

#if defined(CLANBOMBER_SDL2_VULKAN)
#include <stdbool.h>
#include <stddef.h>
#include <limits.h>
#include "clan_vk_frame.h"
#include "SDL_vulkan.h"
#include "clan_shaders.inc"

#define INSTANCE_FUNCS(X) \
    X(vkDestroyInstance) X(vkDestroySurfaceKHR) X(vkEnumeratePhysicalDevices) \
    X(vkGetPhysicalDeviceProperties) X(vkGetPhysicalDeviceFeatures2) X(vkGetPhysicalDeviceFormatProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkCreateDevice) X(vkGetDeviceProcAddr)

#define DEVICE_FUNCS(X) \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) \
    X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) \
    X(vkAcquireNextImageKHR) X(vkQueueSubmit) X(vkQueuePresentKHR) \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) \
    X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) \
    X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) \
    X(vkCreateSemaphore) X(vkDestroySemaphore) \
    X(vkCreateRenderPass) X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) \
    X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) \
    X(vkCreateImageView) X(vkDestroyImageView) \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkMapMemory) X(vkUnmapMemory) \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) \
    X(vkAllocateDescriptorSets) X(vkFreeDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
    X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) \
    X(vkCmdCopyBufferToImage) X(vkCmdPipelineBarrier) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) \
    X(vkCmdClearAttachments) X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdBindVertexBuffers) \
    X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdBindPipeline) X(vkCmdDraw)

typedef struct {
#define FN(name) PFN_##name name;
    INSTANCE_FUNCS(FN)
    DEVICE_FUNCS(FN)
#undef FN
} Dispatch;

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    VkDeviceSize capacity;
    void *map;
} Mapped;

typedef struct Pool {
    VkDescriptorPool handle;
    unsigned free_pairs;
    struct Pool *next;
} Pool;

typedef struct GpuImage {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    Pool *pool;
    VkDescriptorSet descriptors[2];
    struct GpuImage *upload_next;
    const ClanImage *cpu;
    VkDeviceSize offset;
} GpuImage;

typedef struct {
    VkImage image;
    VkImageView view;
    VkFramebuffer framebuffer;
    VkSemaphore ready;
    VkFence presented;
    bool present_pending;
} SwapSlot;

typedef struct {
    VkSwapchainKHR handle;
    VkRenderPass pass;
    VkPipeline copy, blend;
    VkExtent2D extent;
    SwapSlot *slots;
    Uint32 count;
} Swapchain;

typedef struct {
    Dispatch fn;
    VkInstance instance;
    VkSurfaceKHR surface;
    VkDevice device;
    VkQueue queue;
    Uint32 family;
    VkPhysicalDevice physical;
    VkPhysicalDeviceMemoryProperties memory;
    VkPhysicalDeviceProperties props;
    VkCommandPool commands;
    VkCommandBuffer cmd;
    VkFence fence, acquired;
    VkSemaphore acquire;
    bool acquire_pending;
    VkDescriptorSetLayout sampled;
    VkPipelineLayout pipeline_layout;
    VkSampler samplers[2];
    Pool *pools;
    Swapchain swap;
    Mapped staging, vertices;
    ClanImage *white;
    ClanFrame frame;
    bool failed, touched, recreate, device_lost;
} ClanGpu;

/* SDL_DestroyRenderer has no error return. Keep native resources reachable
   after an ambiguous idle result. The static ICD stays resident. A later
   renderer creation retries retirement before opening another device. */
static ClanGpu *quarantined;
static const uint64_t wait_ns = 5000000000ull;
extern SDL_RenderDriver CLAN_VULKAN_RenderDriver;

#define G(s, name, ...) ((s)->fn.name(__VA_ARGS__))
#define TRY(s, name, ...) do { \
    VkResult vr_ = G(s, name, __VA_ARGS__); \
    if (vr_ != VK_SUCCESS) return SDL_SetError(#name " failed: %d", (int)vr_); \
} while (0)

static int load_instance(ClanGpu *s, PFN_vkGetInstanceProcAddr get)
{
#define LOAD(name) do { \
    s->fn.name = (PFN_##name)get(s->instance, #name); \
    if (!s->fn.name) return SDL_SetError("Static RADV missing " #name); \
} while (0);
    INSTANCE_FUNCS(LOAD)
#undef LOAD
    return 0;
}

static int load_device(ClanGpu *s)
{
#define LOAD(name) do { \
    s->fn.name = (PFN_##name)s->fn.vkGetDeviceProcAddr(s->device, #name); \
    if (!s->fn.name) return SDL_SetError("Static RADV missing " #name); \
} while (0);
    DEVICE_FUNCS(LOAD)
#undef LOAD
    return 0;
}

static int find_device(ClanGpu *s)
{
    uint32_t count = 0;
    TRY(s, vkEnumeratePhysicalDevices, s->instance, &count, NULL);
    if (!count || count > 32) {
        return SDL_SetError("Static RADV device count unsupported");
    }
    VkPhysicalDevice devices[32];
    TRY(s, vkEnumeratePhysicalDevices, s->instance, &count, devices);
    for (uint32_t i = 0; i < count; ++i) {
        VkPhysicalDeviceProperties props;
        G(s, vkGetPhysicalDeviceProperties, devices[i], &props);
        if (props.deviceType != VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
            props.deviceType != VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            continue;
        }
        uint32_t n = 0;
        G(s, vkGetPhysicalDeviceQueueFamilyProperties, devices[i], &n, NULL);
        if (!n || n > 64) {
            continue;
        }
        VkQueueFamilyProperties families[64];
        G(s, vkGetPhysicalDeviceQueueFamilyProperties, devices[i], &n, families);
        for (uint32_t q = 0; q < n; ++q) {
            VkBool32 presents = VK_FALSE;
            if (families[q].queueCount && (families[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
                G(s, vkGetPhysicalDeviceSurfaceSupportKHR, devices[i], q, s->surface, &presents) == VK_SUCCESS && presents) {
                s->physical = devices[i];
                s->family = q;
                s->props = props;
                G(s, vkGetPhysicalDeviceMemoryProperties, s->physical, &s->memory);
                return 0;
            }
        }
    }
    return SDL_SetError("Static RADV has no hardware graphics/present queue");
}

static int create_device(ClanGpu *s, SDL_Window *window)
{
    PFN_vkGetInstanceProcAddr get = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
    if (!get) {
        return SDL_SetError("SDL2 static Vulkan is unavailable");
    }
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)get(VK_NULL_HANDLE, "vkCreateInstance");
    const char *extensions[8];
    unsigned count = SDL_arraysize(extensions);
    if (!create) return SDL_SetError("Static RADV missing vkCreateInstance");
    if (!SDL_Vulkan_GetInstanceExtensions(window, &count, extensions)) {
        return -1;
    }
    if (count > SDL_arraysize(extensions) - 2) return SDL_SetError("Too many SDL Vulkan instance extensions");
    extensions[count++] = VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME;
    extensions[count++] = VK_KHR_SURFACE_MAINTENANCE_1_EXTENSION_NAME;
    const VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "ClanBomber 2",
        .apiVersion = VK_API_VERSION_1_1
    };
    const VkInstanceCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app,
        .enabledExtensionCount = count, .ppEnabledExtensionNames = extensions
    };
    VkInstance instance;
    VkResult vr = create(&info, NULL, &instance);
    if (vr != VK_SUCCESS) {
        return SDL_SetError("vkCreateInstance failed: %d", (int)vr);
    }
    s->instance = instance;
    if (load_instance(s, get) < 0 || !SDL_Vulkan_CreateSurface(window, s->instance, &s->surface) ||
        find_device(s) < 0) {
        return -1;
    }

    VkFormatProperties format;
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    G(s, vkGetPhysicalDeviceFormatProperties, s->physical, VK_FORMAT_R8G8B8A8_UNORM, &format);
    if ((format.optimalTilingFeatures & required) != required) {
        return SDL_SetError("Static RADV lacks sampled RGBA8 texture support");
    }

    VkPhysicalDeviceSwapchainMaintenance1FeaturesKHR maintenance = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_KHR
    };
    VkPhysicalDeviceFeatures2 features = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &maintenance};
    G(s, vkGetPhysicalDeviceFeatures2, s->physical, &features);
    if (!maintenance.swapchainMaintenance1) {
        return SDL_SetError("Static RADV lacks swapchain maintenance presentation fences");
    }
    const char *sw[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME};
    const float priority = 1.0f;
    const VkDeviceQueueCreateInfo qi = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1,
        .queueFamilyIndex = s->family, .pQueuePriorities = &priority
    };
    const VkDeviceCreateInfo di = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &maintenance, .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qi, .enabledExtensionCount = SDL_arraysize(sw), .ppEnabledExtensionNames = sw
    };
    VkDevice device;
    TRY(s, vkCreateDevice, s->physical, &di, NULL, &device);
    s->device = device;
    if (load_device(s) < 0) {
        return -1;
    }
    G(s, vkGetDeviceQueue, s->device, s->family, 0, &s->queue);
    SDL_LogInfo(SDL_LOG_CATEGORY_RENDER, "Clan renderer=ps5vulkan device=%s type=%u queue=%u",
                s->props.deviceName, (unsigned)s->props.deviceType, s->family);
    return 0;
}

static int alloc_mem(ClanGpu *s, VkMemoryRequirements req, VkMemoryPropertyFlags flags, VkDeviceMemory *memory)
{
    for (uint32_t i = 0; i < s->memory.memoryTypeCount; ++i) {
        if ((req.memoryTypeBits & (1u << i)) && (s->memory.memoryTypes[i].propertyFlags & flags) == flags) {
            const VkMemoryAllocateInfo ai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = req.size, .memoryTypeIndex = i
            };
            VkDeviceMemory allocated;
            TRY(s, vkAllocateMemory, s->device, &ai, NULL, &allocated);
            *memory = allocated;
            return 0;
        }
    }
    return SDL_SetError("Static RADV memory type unavailable: %x", (unsigned)flags);
}

static void mapped_destroy(ClanGpu *s, Mapped *b)
{
    if (b->map) {
        G(s, vkUnmapMemory, s->device, b->memory);
    }
    if (b->buffer) {
        G(s, vkDestroyBuffer, s->device, b->buffer, NULL);
    }
    if (b->memory) {
        G(s, vkFreeMemory, s->device, b->memory, NULL);
    }
    SDL_zero(*b);
}

static int mapped_ensure(ClanGpu *s, Mapped *b, VkDeviceSize size, VkBufferUsageFlags usage)
{
    if (b->capacity >= size) {
        return 0;
    }
    Mapped next = {0};
    const VkDeviceSize growth = b->capacity > UINT64_MAX / 2 ? size : b->capacity * 2;
    const VkBufferCreateInfo bi = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = SDL_max(size, SDL_max(growth, 65536)), .usage = usage
    };
    VkBuffer buffer;
    TRY(s, vkCreateBuffer, s->device, &bi, NULL, &buffer);
    next.buffer = buffer;
    VkMemoryRequirements req;
    G(s, vkGetBufferMemoryRequirements, s->device, buffer, &req);
    if (alloc_mem(s, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &next.memory) < 0) {
        mapped_destroy(s, &next);
        return -1;
    }
    VkResult vr = G(s, vkBindBufferMemory, s->device, buffer, next.memory, 0);
    if (vr == VK_SUCCESS) {
        void *address;
        vr = G(s, vkMapMemory, s->device, next.memory, 0, VK_WHOLE_SIZE, 0, &address);
        if (vr == VK_SUCCESS) {
            next.map = address;
        }
    }
    if (vr != VK_SUCCESS) {
        mapped_destroy(s, &next);
        return SDL_SetError("RADV staging bind/map failed: %d", (int)vr);
    }
    next.capacity = bi.size;
    mapped_destroy(s, b);
    *b = next;
    return 0;
}

static int view_create(ClanGpu *s, VkImage image, VkFormat format, VkImageView *out)
{
    const VkImageViewCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .viewType = VK_IMAGE_VIEW_TYPE_2D,
        .image = image, .format = format,
        .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
    };
    VkImageView view;
    TRY(s, vkCreateImageView, s->device, &ci, NULL, &view);
    *out = view;
    return 0;
}

static int create_shared(ClanGpu *s)
{
    const VkDescriptorSetLayoutBinding binding = {
        .binding = 0, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1, .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT
    };
    const VkDescriptorSetLayoutCreateInfo si = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, .bindingCount = 1, .pBindings = &binding
    };
    VkDescriptorSetLayout sampled;
    TRY(s, vkCreateDescriptorSetLayout, s->device, &si, NULL, &sampled);
    s->sampled = sampled;

    const VkPushConstantRange c = {VK_SHADER_STAGE_VERTEX_BIT, 0, 4 * sizeof(float)};
    const VkPipelineLayoutCreateInfo li = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1, .pSetLayouts = &sampled,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &c
    };
    VkPipelineLayout layout;
    TRY(s, vkCreatePipelineLayout, s->device, &li, NULL, &layout);
    s->pipeline_layout = layout;

    for (int i = 0; i < 2; ++i) {
        const VkFilter filter = i == 0 ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        const VkSamplerCreateInfo sa = {
            .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = filter, .minFilter = filter,
            .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST, .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
            .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE
        };
        VkSampler sampler;
        TRY(s, vkCreateSampler, s->device, &sa, NULL, &sampler);
        s->samplers[i] = sampler;
    }

    const VkCommandPoolCreateInfo p = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, .queueFamilyIndex = s->family,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT
    };
    VkCommandPool pool;
    TRY(s, vkCreateCommandPool, s->device, &p, NULL, &pool);
    s->commands = pool;

    const VkCommandBufferAllocateInfo ca = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1
    };
    TRY(s, vkAllocateCommandBuffers, s->device, &ca, &s->cmd);

    const VkFenceCreateInfo fi = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence;
    TRY(s, vkCreateFence, s->device, &fi, NULL, &fence);
    s->fence = fence;
    TRY(s, vkCreateFence, s->device, &fi, NULL, &fence);
    s->acquired = fence;

    const VkSemaphoreCreateInfo sem = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquire;
    TRY(s, vkCreateSemaphore, s->device, &sem, NULL, &acquire);
    s->acquire = acquire;
    return 0;
}

static void texture_free(void *owner, void *handle)
{
    ClanGpu *s = owner;
    GpuImage *t = handle;
    if (t->pool) {
        VkResult vr = G(s, vkFreeDescriptorSets, s->device, t->pool->handle, 2, t->descriptors);
        if (vr == VK_SUCCESS) {
            ++t->pool->free_pairs;
        } else {
            SDL_LogError(SDL_LOG_CATEGORY_RENDER, "Clan vkFreeDescriptorSets=%d", (int)vr);
        }
    }
    if (t->view) G(s, vkDestroyImageView, s->device, t->view, NULL);
    if (t->image) G(s, vkDestroyImage, s->device, t->image, NULL);
    if (t->memory) G(s, vkFreeMemory, s->device, t->memory, NULL);
    SDL_free(t);
}

static int allocate_sets(ClanGpu *s, Pool *p, GpuImage *t)
{
    const VkDescriptorSetLayout layouts[] = {s->sampled, s->sampled};
    const VkDescriptorSetAllocateInfo si = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, .descriptorPool = p->handle,
        .descriptorSetCount = 2, .pSetLayouts = layouts
    };
    VkResult vr = G(s, vkAllocateDescriptorSets, s->device, &si, t->descriptors);
    if (vr == VK_ERROR_OUT_OF_POOL_MEMORY || vr == VK_ERROR_FRAGMENTED_POOL) {
        return 1;
    }
    if (vr != VK_SUCCESS) {
        return SDL_SetError("vkAllocateDescriptorSets failed: %d", (int)vr);
    }
    t->pool = p;
    --p->free_pairs;
    return 0;
}

static int sampled_sets(ClanGpu *s, GpuImage *t)
{
    for (Pool *p = s->pools; p; p = p->next) {
        if (!p->free_pairs) continue;
        const int result = allocate_sets(s, p, t);
        if (result <= 0) {
            return result;
        }
    }
    Pool *p = SDL_calloc(1, sizeof(*p));
    if (!p) {
        return SDL_OutOfMemory();
    }
    const VkDescriptorPoolSize cap = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512};
    const VkDescriptorPoolCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = 512, .poolSizeCount = 1, .pPoolSizes = &cap
    };
    VkResult vr = G(s, vkCreateDescriptorPool, s->device, &ci, NULL, &p->handle);
    if (vr != VK_SUCCESS) {
        SDL_free(p);
        return SDL_SetError("vkCreateDescriptorPool failed: %d", (int)vr);
    }
    p->free_pairs = 256;
    p->next = s->pools;
    s->pools = p;
    const int result = allocate_sets(s, p, t);
    return result > 0 ? SDL_SetError("New Vulkan descriptor pool rejected allocation") : result;
}

static GpuImage *texture_create(ClanGpu *s, ClanImage *cpu)
{
    const VkImageCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
        .format = VK_FORMAT_R8G8B8A8_UNORM, .extent = {(uint32_t)cpu->w, (uint32_t)cpu->h, 1},
        .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT, .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
    };
    GpuImage *t = SDL_calloc(1, sizeof(*t));
    if (!t) {
        SDL_OutOfMemory();
        return NULL;
    }
    VkImage image;
    VkResult vr = G(s, vkCreateImage, s->device, &ci, NULL, &image);
    if (vr != VK_SUCCESS) {
        SDL_SetError("vkCreateImage failed: %d", (int)vr);
        goto fail;
    }
    t->image = image;
    VkMemoryRequirements req;
    G(s, vkGetImageMemoryRequirements, s->device, image, &req);
    if (alloc_mem(s, req, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &t->memory) < 0) {
        goto fail;
    }
    vr = G(s, vkBindImageMemory, s->device, image, t->memory, 0);
    if (vr != VK_SUCCESS) {
        SDL_SetError("vkBindImageMemory failed: %d", (int)vr);
        goto fail;
    }
    if (view_create(s, image, ci.format, &t->view) < 0 || sampled_sets(s, t) < 0) {
        goto fail;
    }
    for (int i = 0; i < 2; ++i) {
        const VkDescriptorImageInfo ii = {s->samplers[i], t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet wr = {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = t->descriptors[i], .dstBinding = 0,
            .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, .pImageInfo = &ii
        };
        G(s, vkUpdateDescriptorSets, s->device, 1, &wr, 0, NULL);
    }
    t->cpu = cpu;
    cpu->gpu = t;
    cpu->owner = s;
    cpu->free_gpu = texture_free;
    return t;
fail:
    texture_free(s, t);
    return NULL;
}


static void swap_destroy(ClanGpu *s, Swapchain *swap)
{
    if (swap->slots) {
        for (uint32_t i = 0; i < swap->count; ++i) {
            SwapSlot *slot = &swap->slots[i];
            if (slot->framebuffer) G(s, vkDestroyFramebuffer, s->device, slot->framebuffer, NULL);
            if (slot->view) G(s, vkDestroyImageView, s->device, slot->view, NULL);
            if (slot->presented) G(s, vkDestroyFence, s->device, slot->presented, NULL);
            if (slot->ready) G(s, vkDestroySemaphore, s->device, slot->ready, NULL);
        }
        SDL_free(swap->slots);
    }
    if (swap->blend) G(s, vkDestroyPipeline, s->device, swap->blend, NULL);
    if (swap->copy) G(s, vkDestroyPipeline, s->device, swap->copy, NULL);
    if (swap->pass) G(s, vkDestroyRenderPass, s->device, swap->pass, NULL);
    if (swap->handle) G(s, vkDestroySwapchainKHR, s->device, swap->handle, NULL);
    SDL_zero(*swap);
}

static int make_pass(ClanGpu *s, Swapchain *swap, VkFormat format)
{
    const VkAttachmentDescription attachment = {
        .format = format, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED, .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
    };
    const VkAttachmentReference color = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription sub = {
        .pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS, .colorAttachmentCount = 1, .pColorAttachments = &color
    };
    /* The acquire semaphore only gates writes to the swapchain. */
    const VkSubpassDependency dep = {
        .srcSubpass = VK_SUBPASS_EXTERNAL, .dstSubpass = 0,
        .srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
    };
    const VkRenderPassCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, .attachmentCount = 1, .pAttachments = &attachment,
        .subpassCount = 1, .pSubpasses = &sub, .dependencyCount = 1, .pDependencies = &dep
    };
    VkRenderPass pass;
    TRY(s, vkCreateRenderPass, s->device, &ci, NULL, &pass);
    swap->pass = pass;
    return 0;
}

static int shader(ClanGpu *s, const uint32_t *code, size_t size, VkShaderModule *m)
{
    const VkShaderModuleCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = code
    };
    VkShaderModule module;
    TRY(s, vkCreateShaderModule, s->device, &ci, NULL, &module);
    *m = module;
    return 0;
}

static int make_pipelines(ClanGpu *s, Swapchain *swap)
{
    VkShaderModule m[2] = {0};
    if (shader(s, clan_copy_vert, sizeof(clan_copy_vert), &m[0]) < 0 ||
        shader(s, clan_copy_frag, sizeof(clan_copy_frag), &m[1]) < 0) {
        if (m[0]) G(s, vkDestroyShaderModule, s->device, m[0], NULL);
        return -1;
    }
    const VkPipelineShaderStageCreateInfo stages[] = {
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
          .module = m[0], .pName = "main" },
        { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
          .module = m[1], .pName = "main" }
    };
    const VkVertexInputBindingDescription binding = {0, sizeof(ClanVkCopyVertex), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attrs[] = {
        {0, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ClanVkCopyVertex, position)},
        {1, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(ClanVkCopyVertex, uv)},
        {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ClanVkCopyVertex, color)}
    };
    const VkPipelineVertexInputStateCreateInfo vertex = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount = 1, .pVertexBindingDescriptions = &binding,
        .vertexAttributeDescriptionCount = SDL_arraysize(attrs), .pVertexAttributeDescriptions = attrs
    };
    const VkPipelineInputAssemblyStateCreateInfo ia = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST
    };
    const VkPipelineViewportStateCreateInfo view = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .scissorCount = 1
    };
    const VkPipelineRasterizationStateCreateInfo rast = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f
    };
    const VkPipelineMultisampleStateCreateInfo samples = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT
    };
    VkPipelineColorBlendAttachmentState blend = {
        .srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA, .dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        .colorBlendOp = VK_BLEND_OP_ADD, .srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE,
        .dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, .alphaBlendOp = VK_BLEND_OP_ADD,
        .colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT
    };
    const VkPipelineColorBlendStateCreateInfo color = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &blend
    };
    const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dynamic = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount = SDL_arraysize(states), .pDynamicStates = states
    };
    const VkGraphicsPipelineCreateInfo ci = {
        .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .stageCount = SDL_arraysize(stages), .pStages = stages,
        .pVertexInputState = &vertex, .pInputAssemblyState = &ia, .pViewportState = &view,
        .pRasterizationState = &rast, .pMultisampleState = &samples, .pColorBlendState = &color,
        .pDynamicState = &dynamic, .layout = s->pipeline_layout, .renderPass = swap->pass, .basePipelineIndex = -1
    };
    VkResult result = G(s, vkCreateGraphicsPipelines, s->device, VK_NULL_HANDLE, 1, &ci, NULL, &swap->copy);
    if (result == VK_SUCCESS) {
        blend.blendEnable = VK_TRUE;
        result = G(s, vkCreateGraphicsPipelines, s->device, VK_NULL_HANDLE, 1, &ci, NULL, &swap->blend);
    }
    G(s, vkDestroyShaderModule, s->device, m[1], NULL);
    G(s, vkDestroyShaderModule, s->device, m[0], NULL);
    return result == VK_SUCCESS ? 0 : SDL_SetError("Clan vkCreateGraphicsPipelines failed: %d", (int)result);
}

static int make_swap_images(ClanGpu *s, Swapchain *swap, VkFormat format)
{
    uint32_t n = 0;
    TRY(s, vkGetSwapchainImagesKHR, s->device, swap->handle, &n, NULL);
    if (!n || n > 32) {
        return SDL_SetError("Clan Vulkan swapchain image count unsupported");
    }
    VkImage images[32];
    TRY(s, vkGetSwapchainImagesKHR, s->device, swap->handle, &n, images);
    swap->slots = SDL_calloc(n, sizeof(*swap->slots));
    if (!swap->slots) {
        return SDL_OutOfMemory();
    }
    swap->count = n;
    for (uint32_t i = 0; i < n; ++i) {
        SwapSlot *slot = &swap->slots[i];
        slot->image = images[i];
        if (view_create(s, slot->image, format, &slot->view) < 0) {
            return -1;
        }
        const VkFramebufferCreateInfo fb = {
            .sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, .renderPass = swap->pass,
            .attachmentCount = 1, .pAttachments = &slot->view, .width = swap->extent.width,
            .height = swap->extent.height, .layers = 1
        };
        VkFramebuffer framebuffer;
        TRY(s, vkCreateFramebuffer, s->device, &fb, NULL, &framebuffer);
        slot->framebuffer = framebuffer;
        const VkSemaphoreCreateInfo sm = {.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore ready;
        TRY(s, vkCreateSemaphore, s->device, &sm, NULL, &ready);
        slot->ready = ready;
        const VkFenceCreateInfo f = {.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence presented;
        TRY(s, vkCreateFence, s->device, &f, NULL, &presented);
        slot->presented = presented;
    }
    return 0;
}

static int create_swap(ClanGpu *s, SDL_Window *window)
{
    VkSurfaceCapabilitiesKHR caps;
    TRY(s, vkGetPhysicalDeviceSurfaceCapabilitiesKHR, s->physical, s->surface, &caps);
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
        return SDL_SetError("Clan Vulkan swapchain cannot be a color attachment");
    }
    uint32_t n = 0;
    TRY(s, vkGetPhysicalDeviceSurfaceFormatsKHR, s->physical, s->surface, &n, NULL);
    if (!n || n > 64) {
        return SDL_SetError("Clan Vulkan surface format count unsupported");
    }
    VkSurfaceFormatKHR formats[64];
    TRY(s, vkGetPhysicalDeviceSurfaceFormatsKHR, s->physical, s->surface, &n, formats);
    VkSurfaceFormatKHR chosen = {.format = VK_FORMAT_UNDEFINED};
    for (uint32_t i = 0; i < n; ++i) {
        if (formats[i].format == VK_FORMAT_B8G8R8A8_UNORM ||
            (chosen.format == VK_FORMAT_UNDEFINED && formats[i].format == VK_FORMAT_R8G8B8A8_UNORM)) {
            chosen = formats[i];
        }
    }
    if (n == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
        chosen = (VkSurfaceFormatKHR){VK_FORMAT_B8G8R8A8_UNORM, formats[0].colorSpace};
    }
    if (chosen.format == VK_FORMAT_UNDEFINED) {
        return SDL_SetError("Clan Vulkan surface does not support UNORM SDR output");
    }

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        int w, h;
        SDL_Vulkan_GetDrawableSize(window, &w, &h);
        if (w <= 0 || h <= 0) {
            return SDL_SetError("Clan Vulkan drawable extent unavailable");
        }
        extent.width = SDL_clamp((uint32_t)w, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = SDL_clamp((uint32_t)h, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (!extent.width || !extent.height || extent.width > s->props.limits.maxFramebufferWidth ||
        extent.height > s->props.limits.maxFramebufferHeight ||
        extent.width > s->props.limits.maxViewportDimensions[0] ||
        extent.height > s->props.limits.maxViewportDimensions[1]) {
        return SDL_SetError("Clan Vulkan framebuffer extent unsupported");
    }

    const VkCompositeAlphaFlagsKHR alpha = caps.supportedCompositeAlpha;
    if (!alpha) {
        return SDL_SetError("Clan Vulkan surface composite alpha unavailable");
    }
    uint32_t images = caps.minImageCount + (caps.minImageCount < UINT32_MAX);
    if (caps.maxImageCount) images = SDL_min(images, caps.maxImageCount);
    const VkSwapchainCreateInfoKHR ci = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = s->surface,
        .minImageCount = images, .imageFormat = chosen.format, .imageColorSpace = chosen.colorSpace,
        .imageExtent = extent, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = caps.currentTransform,
        .compositeAlpha = (VkCompositeAlphaFlagBitsKHR)(alpha & (0u - alpha)),
        .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE, .oldSwapchain = s->swap.handle
    };
    Swapchain next = {.extent = extent};
    VkSwapchainKHR handle;
    TRY(s, vkCreateSwapchainKHR, s->device, &ci, NULL, &handle);
    next.handle = handle;
    if (make_pass(s, &next, chosen.format) < 0 || make_pipelines(s, &next) < 0 ||
        make_swap_images(s, &next, chosen.format) < 0) {
        swap_destroy(s, &next);
        return -1;
    }
    swap_destroy(s, &s->swap);
    s->swap = next;
    s->recreate = false;
    SDL_LogInfo(SDL_LOG_CATEGORY_RENDER, "Clan RADV swapchain=%ux%u images=%u format=%u",
                extent.width, extent.height, next.count, (unsigned)chosen.format);
    return 0;
}

static int prepare_frame(ClanGpu *s, GpuImage **uploads)
{
    ClanFrame *frame = &s->frame;
    VkDeviceSize upload_bytes = 0;
    for (size_t i = 0; i < frame->used_ops; ++i) {
        ClanImage *image = frame->ops[i].image;
        if (image && !image->gpu) {
            GpuImage *gpu = texture_create(s, image);
            if (!gpu) {
                return -1;
            }
            VkDeviceSize size = (VkDeviceSize)image->w * image->h * 4;
            if (upload_bytes > SIZE_MAX - size) {
                return SDL_OutOfMemory();
            }
            gpu->offset = upload_bytes;
            gpu->upload_next = *uploads;
            *uploads = gpu;
            upload_bytes += size;
        }
    }
    const size_t vertex_bytes = frame->used_vertices * sizeof(*frame->vertices);
    if (mapped_ensure(s, &s->vertices, vertex_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) < 0 ||
        mapped_ensure(s, &s->staging, upload_bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT) < 0) {
        return -1;
    }
    if (vertex_bytes) SDL_memcpy(s->vertices.map, frame->vertices, vertex_bytes);
    for (GpuImage *g = *uploads; g; g = g->upload_next) {
        const ClanImage *image = g->cpu;
        SDL_memcpy((Uint8 *)s->staging.map + (size_t)g->offset, image->pixels, (size_t)image->w * image->h * 4);
    }
    return 0;
}

static void record_uploads(ClanGpu *s, const GpuImage *uploads)
{
    for (const GpuImage *g = uploads; g; g = g->upload_next) {
        VkImageMemoryBarrier b = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = g->image, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}
        };
        G(s, vkCmdPipelineBarrier, s->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
          0, 0, NULL, 0, NULL, 1, &b);
        const VkBufferImageCopy copy = {
            .bufferOffset = g->offset, .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
            .imageExtent = {(uint32_t)g->cpu->w, (uint32_t)g->cpu->h, 1}
        };
        G(s, vkCmdCopyBufferToImage, s->cmd, s->staging.buffer, g->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        G(s, vkCmdPipelineBarrier, s->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
          0, 0, NULL, 0, NULL, 1, &b);
    }
}

static bool draw_scissor(const ClanOp *op, VkExtent2D extent, VkRect2D *scissor)
{
    if (op->viewport.w <= 0 || op->viewport.h <= 0) {
        return false;
    }
    int64_t x0 = SDL_max(op->viewport.x, 0), y0 = SDL_max(op->viewport.y, 0);
    int64_t x1 = SDL_min((int64_t)op->viewport.x + op->viewport.w, extent.width);
    int64_t y1 = SDL_min((int64_t)op->viewport.y + op->viewport.h, extent.height);
    if (op->clipping) {
        const int64_t cx = (int64_t)op->viewport.x + op->clip.x;
        const int64_t cy = (int64_t)op->viewport.y + op->clip.y;
        x0 = SDL_max(x0, cx); y0 = SDL_max(y0, cy);
        x1 = SDL_min(x1, cx + op->clip.w); y1 = SDL_min(y1, cy + op->clip.h);
    }
    if (x1 <= x0 || y1 <= y0) return false;
    *scissor = (VkRect2D){{(int32_t)x0, (int32_t)y0}, {(uint32_t)(x1 - x0), (uint32_t)(y1 - y0)}};
    return true;
}

static void record_draws(ClanGpu *s, const SwapSlot *slot)
{
    const VkClearValue black = {.color = {{0, 0, 0, 1}}};
    const VkRect2D full = {{0, 0}, s->swap.extent};
    const VkRenderPassBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, .renderPass = s->swap.pass,
        .framebuffer = slot->framebuffer, .renderArea = full, .clearValueCount = 1, .pClearValues = &black
    };
    G(s, vkCmdBeginRenderPass, s->cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    for (size_t i = 0; i < s->frame.used_ops; ++i) {
        const ClanOp *op = &s->frame.ops[i];
        if (op->clear) {
            const VkClearAttachment a = {
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .colorAttachment = 0,
                .clearValue.color = {{op->color.r / 255.0f, op->color.g / 255.0f,
                                     op->color.b / 255.0f, op->color.a / 255.0f}}
            };
            const VkClearRect rect = {full, 0, 1};
            G(s, vkCmdClearAttachments, s->cmd, 1, &a, 1, &rect);
            continue;
        }
        VkRect2D scissor;
        if (!draw_scissor(op, s->swap.extent, &scissor)) continue;
        const VkViewport viewport = {0, 0, s->swap.extent.width, s->swap.extent.height, 0, 1};
        GpuImage *t = op->image->gpu;
        const VkDescriptorSet set = t->descriptors[op->scale == SDL_ScaleModeNearest ? 0 : 1];
        const VkPipeline pipeline = op->blend == SDL_BLENDMODE_BLEND ? s->swap.blend : s->swap.copy;
        const VkDeviceSize offset = op->first * sizeof(ClanVkCopyVertex);
        const float projection[] = {viewport.width, viewport.height, op->viewport.x, op->viewport.y};
        G(s, vkCmdSetViewport, s->cmd, 0, 1, &viewport);
        G(s, vkCmdSetScissor, s->cmd, 0, 1, &scissor);
        G(s, vkCmdBindPipeline, s->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        G(s, vkCmdBindVertexBuffers, s->cmd, 0, 1, &s->vertices.buffer, &offset);
        G(s, vkCmdBindDescriptorSets, s->cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s->pipeline_layout, 0, 1, &set, 0, NULL);
        G(s, vkCmdPushConstants, s->cmd, s->pipeline_layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(projection), projection);
        G(s, vkCmdDraw, s->cmd, (uint32_t)op->count, 1, 0, 0);
    }
    G(s, vkCmdEndRenderPass, s->cmd);
}



static VkResult wait_pending(ClanGpu *s, VkFence fence, bool *pending)
{
    if (!*pending) return VK_SUCCESS;
    const VkResult vr = G(s, vkWaitForFences, s->device, 1, &fence, VK_TRUE, wait_ns);
    if (vr == VK_SUCCESS) *pending = false;
    return vr;
}

static VkResult wait_wsi(ClanGpu *s)
{
    VkResult vr = wait_pending(s, s->acquired, &s->acquire_pending);
    for (uint32_t i = 0; vr == VK_SUCCESS && i < s->swap.count; ++i) {
        SwapSlot *slot = &s->swap.slots[i];
        vr = wait_pending(s, slot->presented, &slot->present_pending);
    }
    return vr;
}

static int gpu_release(ClanGpu *s)
{
    if (s->touched && !s->device_lost) {
        VkResult vr = G(s, vkDeviceWaitIdle, s->device);
        if (vr == VK_SUCCESS) vr = wait_wsi(s);
        if (vr != VK_SUCCESS && vr != VK_ERROR_DEVICE_LOST) {
            return SDL_SetError("Clan Vulkan cannot retire device resources: %d", (int)vr);
        }
    }
    if (s->commands) G(s, vkDestroyCommandPool, s->device, s->commands, NULL);
    ClanFrame_Destroy(&s->frame);
    ClanImage_Release(s->white);
    mapped_destroy(s, &s->vertices);
    mapped_destroy(s, &s->staging);
    swap_destroy(s, &s->swap);
    if (s->acquire) G(s, vkDestroySemaphore, s->device, s->acquire, NULL);
    if (s->fence) G(s, vkDestroyFence, s->device, s->fence, NULL);
    if (s->acquired) G(s, vkDestroyFence, s->device, s->acquired, NULL);
    while (s->pools) {
        Pool *p = s->pools;
        s->pools = p->next;
        G(s, vkDestroyDescriptorPool, s->device, p->handle, NULL);
        SDL_free(p);
    }
    for (int i = 0; i < 2; ++i) {
        if (s->samplers[i]) G(s, vkDestroySampler, s->device, s->samplers[i], NULL);
    }
    if (s->pipeline_layout) G(s, vkDestroyPipelineLayout, s->device, s->pipeline_layout, NULL);
    if (s->sampled) G(s, vkDestroyDescriptorSetLayout, s->device, s->sampled, NULL);
    if (s->device && s->fn.vkDestroyDevice) G(s, vkDestroyDevice, s->device, NULL);
    if (s->surface) G(s, vkDestroySurfaceKHR, s->instance, s->surface, NULL);
    if (s->instance && s->fn.vkDestroyInstance) G(s, vkDestroyInstance, s->instance, NULL);
    SDL_free(s);
    return 0;
}

static int stop_renderer(ClanGpu *s, const char *op, VkResult vr)
{
    s->failed = true;
    s->device_lost |= vr == VK_ERROR_DEVICE_LOST;
    if (op) SDL_SetError("Clan %s failed: %d", op, (int)vr);
    SDL_LogError(SDL_LOG_CATEGORY_RENDER, "%s", SDL_GetError());
    return -1;
}

static int rebuild_swap(SDL_Renderer *renderer, ClanGpu *s)
{
    VkResult vr = G(s, vkDeviceWaitIdle, s->device);
    if (vr != VK_SUCCESS) return stop_renderer(s, "vkDeviceWaitIdle during swapchain rebuild", vr);
    vr = wait_wsi(s);
    if (vr != VK_SUCCESS) return stop_renderer(s, "WSI retirement during swapchain rebuild", vr);
    s->touched = false;
    const VkExtent2D before = s->swap.extent;
    if (create_swap(s, renderer->window) < 0) return stop_renderer(s, NULL, VK_SUCCESS);
    if (before.width == s->swap.extent.width && before.height == s->swap.extent.height) return 0;

    /* The fullscreen game scales 800x600 coordinates in SDL before queuing.
       A changed physical extent takes effect when the game builds its next frame. */
    ClanFrame_Reset(&s->frame);
    s->frame.viewport = (SDL_Rect){0, 0, s->swap.extent.width, s->swap.extent.height};
    if (SDL_RenderSetScale(renderer, s->swap.extent.width / 800.0f, s->swap.extent.height / 600.0f) < 0 ||
        SDL_RenderSetViewport(renderer, NULL) < 0) {
        return stop_renderer(s, NULL, VK_SUCCESS);
    }
    return 1;
}

static int CLAN_Present(SDL_Renderer *renderer)
{
    ClanGpu *s = renderer->driverdata;
    if (s->failed) return SDL_SetError("Clan Vulkan renderer stopped");
    if (s->recreate) {
        const int result = rebuild_swap(renderer, s);
        if (result) return result < 0 ? -1 : 0;
    }
    uint32_t index = 0;
    s->touched = true;
    VkResult vr = G(s, vkAcquireNextImageKHR, s->device, s->swap.handle, wait_ns,
                    s->acquire, s->acquired, &index);
    if (vr == VK_ERROR_OUT_OF_DATE_KHR) {
        const int result = rebuild_swap(renderer, s);
        if (result) return result < 0 ? -1 : 0;
        s->touched = true;
        vr = G(s, vkAcquireNextImageKHR, s->device, s->swap.handle, wait_ns,
               s->acquire, s->acquired, &index);
    }
    if (vr == VK_ERROR_OUT_OF_DATE_KHR || vr == VK_TIMEOUT || vr == VK_NOT_READY) {
        s->recreate = vr == VK_ERROR_OUT_OF_DATE_KHR;
        ClanFrame_Reset(&s->frame); /* Acquire supplied no image and no commands were submitted. */
        return SDL_SetError("Clan Vulkan drawable temporarily unavailable: %d", (int)vr);
    }
    if (vr != VK_SUCCESS && vr != VK_SUBOPTIMAL_KHR) {
        s->acquire_pending = vr != VK_ERROR_DEVICE_LOST && vr != VK_ERROR_SURFACE_LOST_KHR &&
                            vr != VK_ERROR_OUT_OF_HOST_MEMORY && vr != VK_ERROR_OUT_OF_DEVICE_MEMORY;
        return stop_renderer(s, "vkAcquireNextImageKHR", vr);
    }
    s->recreate = vr == VK_SUBOPTIMAL_KHR;
    s->acquire_pending = true;
    vr = wait_pending(s, s->acquired, &s->acquire_pending);
    if (vr != VK_SUCCESS) return stop_renderer(s, "acquire fence", vr);
    vr = G(s, vkResetFences, s->device, 1, &s->acquired);
    if (vr != VK_SUCCESS) return stop_renderer(s, "reset acquire fence", vr);
    if (index >= s->swap.count) {
        return stop_renderer(s, "invalid swapchain image index", VK_ERROR_UNKNOWN);
    }

    SwapSlot *slot = &s->swap.slots[index];
    if (slot->present_pending) {
        vr = wait_pending(s, slot->presented, &slot->present_pending);
        if (vr != VK_SUCCESS) return stop_renderer(s, "present fence", vr);
        vr = G(s, vkResetFences, s->device, 1, &slot->presented);
        if (vr != VK_SUCCESS) return stop_renderer(s, "reset present fence", vr);
    }

    GpuImage *uploads = NULL;
    if (prepare_frame(s, &uploads) < 0) return stop_renderer(s, NULL, VK_SUCCESS);
    vr = G(s, vkResetCommandBuffer, s->cmd, 0);
    if (vr != VK_SUCCESS) return stop_renderer(s, "vkResetCommandBuffer", vr);
    const VkCommandBufferBeginInfo begin = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT
    };
    vr = G(s, vkBeginCommandBuffer, s->cmd, &begin);
    if (vr != VK_SUCCESS) return stop_renderer(s, "vkBeginCommandBuffer", vr);
    record_uploads(s, uploads);
    record_draws(s, slot);
    vr = G(s, vkEndCommandBuffer, s->cmd);
    if (vr != VK_SUCCESS) return stop_renderer(s, "vkEndCommandBuffer", vr);

    const VkPipelineStageFlags wait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1,
        .pWaitSemaphores = &s->acquire, .pWaitDstStageMask = &wait,
        .commandBufferCount = 1, .pCommandBuffers = &s->cmd,
        .signalSemaphoreCount = 1, .pSignalSemaphores = &slot->ready
    };
    vr = G(s, vkQueueSubmit, s->queue, 1, &submit, s->fence);
    if (vr != VK_SUCCESS) return stop_renderer(s, "vkQueueSubmit", vr);

    const VkSwapchainPresentFenceInfoKHR present_fence = {
        .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR,
        .swapchainCount = 1, .pFences = &slot->presented
    };
    const VkPresentInfoKHR present = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .pNext = &present_fence, .waitSemaphoreCount = 1,
        .pWaitSemaphores = &slot->ready, .swapchainCount = 1,
        .pSwapchains = &s->swap.handle, .pImageIndices = &index
    };
    const VkResult shown = G(s, vkQueuePresentKHR, s->queue, &present);
    /* OOM returns before enqueue, while out-of-date and surface loss still enqueue the wait. */
    slot->present_pending = shown != VK_ERROR_OUT_OF_HOST_MEMORY && shown != VK_ERROR_OUT_OF_DEVICE_MEMORY;
    if (shown != VK_SUCCESS && shown != VK_SUBOPTIMAL_KHR && shown != VK_ERROR_OUT_OF_DATE_KHR) {
        return stop_renderer(s, "vkQueuePresentKHR", shown);
    }
    s->recreate |= shown != VK_SUCCESS;

    vr = G(s, vkWaitForFences, s->device, 1, &s->fence, VK_TRUE, wait_ns);
    if (vr != VK_SUCCESS) return stop_renderer(s, "vkWaitForFences", vr);

    /* Every texture view, descriptor and mapped vertex/upload buffer is now
       idle for graphics. Presentation still owns its image-specific semaphore. */
    while (uploads) {
        GpuImage *next = uploads->upload_next;
        uploads->cpu = NULL;
        uploads->upload_next = NULL;
        uploads = next;
    }
    ClanFrame_Reset(&s->frame);
    vr = G(s, vkResetFences, s->device, 1, &s->fence);
    if (vr != VK_SUCCESS) return stop_renderer(s, "vkResetFences", vr);
    return 0;
}

static int CLAN_OutputSize(SDL_Renderer *renderer, int *w, int *h)
{
    ClanGpu *s = renderer->driverdata;
    if (w) *w = (int)s->swap.extent.width;
    if (h) *h = (int)s->swap.extent.height;
    return 0;
}

static SDL_bool CLAN_BlendMode(SDL_Renderer *renderer, SDL_BlendMode blend)
{
    (void)renderer;
    return blend == SDL_BLENDMODE_NONE || blend == SDL_BLENDMODE_BLEND ? SDL_TRUE : SDL_FALSE;
}

static int CLAN_CreateTexture(SDL_Renderer *renderer, SDL_Texture *texture)
{
    ClanGpu *s = renderer->driverdata;
    if (s->failed) return SDL_SetError("Clan Vulkan renderer stopped");
    if (texture->format != SDL_PIXELFORMAT_RGBA32 || texture->access != SDL_TEXTUREACCESS_STATIC) {
        return SDL_Unsupported();
    }
    texture->driverdata = ClanImage_Create(texture->w, texture->h);
    return texture->driverdata ? 0 : -1;
}

static int CLAN_UpdateTexture(SDL_Renderer *renderer, SDL_Texture *texture,
                              const SDL_Rect *rect, const void *pixels, int pitch)
{
    ClanGpu *s = renderer->driverdata;
    ClanImage *image = texture->driverdata;
    if (s->failed) return SDL_SetError("Clan Vulkan renderer stopped");
    const int result = ClanImage_Update(&image, rect, pixels, pitch);
    if (!result) texture->driverdata = image;
    return result;
}

static void CLAN_DestroyTexture(SDL_Renderer *renderer, SDL_Texture *texture)
{
    (void)renderer;
    ClanImage_Release(texture->driverdata);
    texture->driverdata = NULL;
}

static void CLAN_SetScale(SDL_Renderer *renderer, SDL_Texture *texture, SDL_ScaleMode scale)
{
    (void)renderer;
    (void)texture;
    (void)scale; /* QueueCopy captures SDL's scale mode with the copied vertices. */
}

static int CLAN_QueueState(SDL_Renderer *renderer, SDL_RenderCommand *cmd)
{
    (void)renderer;
    (void)cmd;
    return 0; /* SDL supplies the viewport and color in its queue. */
}

static int CLAN_UnsupportedLines(SDL_Renderer *renderer, SDL_RenderCommand *cmd,
                                 const SDL_FPoint *points, int count)
{
    (void)renderer;
    (void)cmd;
    (void)points;
    (void)count;
    return SDL_Unsupported(); /* ClanBomber draws textured quads, fills and points. */
}

static int CLAN_RunQueue(SDL_Renderer *renderer, SDL_RenderCommand *cmd, void *vertices, size_t bytes)
{
    ClanGpu *s = renderer->driverdata;
    if (s->failed) return SDL_SetError("Clan Vulkan renderer stopped");
    if (ClanFrame_Append(&s->frame, cmd, vertices, bytes, s->white) < 0) {
        return stop_renderer(s, NULL, VK_SUCCESS);
    }
    return 0;
}

static void CLAN_DestroyRenderer(SDL_Renderer *renderer)
{
    ClanGpu *s = renderer->driverdata;
    if (gpu_release(s) < 0) {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "%s", SDL_GetError());
        quarantined = s;
    }
    SDL_free(renderer);
}

static SDL_Renderer *CLAN_CreateRenderer(SDL_Window *window, Uint32 flags)
{
    (void)flags; /* Native display always uses FIFO. */
    if (quarantined) {
        if (gpu_release(quarantined) < 0) return NULL;
        quarantined = NULL;
    }
    if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN)) {
        SDL_SetError("The ps5vulkan renderer requires an SDL_WINDOW_VULKAN window");
        return NULL;
    }
    SDL_Renderer *renderer = SDL_calloc(1, sizeof(*renderer));
    ClanGpu *s = SDL_calloc(1, sizeof(*s));
    if (!renderer || !s) {
        SDL_free(renderer);
        SDL_free(s);
        SDL_OutOfMemory();
        return NULL;
    }
    renderer->driverdata = s;
    renderer->window = window;
    if (create_device(s, window) < 0 || create_shared(s) < 0 || create_swap(s, window) < 0) {
        CLAN_DestroyRenderer(renderer);
        return NULL;
    }
    s->white = ClanImage_Create(1, 1);
    if (!s->white) {
        CLAN_DestroyRenderer(renderer);
        return NULL;
    }
    SDL_memset(s->white->pixels, 255, 4);
    s->frame.viewport = (SDL_Rect){0, 0, s->swap.extent.width, s->swap.extent.height};

    renderer->GetOutputSize = CLAN_OutputSize;
    renderer->SupportsBlendMode = CLAN_BlendMode;
    renderer->CreateTexture = CLAN_CreateTexture;
    renderer->UpdateTexture = CLAN_UpdateTexture;
    renderer->DestroyTexture = CLAN_DestroyTexture;
    renderer->SetTextureScaleMode = CLAN_SetScale;
    renderer->QueueSetViewport = CLAN_QueueState;
    renderer->QueueSetDrawColor = CLAN_QueueState;
    renderer->QueueDrawPoints = ClanQueue_Points;
    renderer->QueueDrawLines = CLAN_UnsupportedLines;
    renderer->QueueFillRects = ClanQueue_Fill;
    renderer->QueueCopy = ClanVk_QueueCopy;
    renderer->RunCommandQueue = CLAN_RunQueue;
    renderer->RenderPresent = CLAN_Present;
    renderer->DestroyRenderer = CLAN_DestroyRenderer;
    renderer->always_batch = SDL_TRUE;
    renderer->info = CLAN_VULKAN_RenderDriver.info;
    renderer->info.max_texture_width = renderer->info.max_texture_height =
        (int)SDL_min(s->props.limits.maxImageDimension2D, 16384u);
    return renderer;
}

SDL_RenderDriver CLAN_VULKAN_RenderDriver = {
    .CreateRenderer = CLAN_CreateRenderer,
    .info = {
        .name = "ps5vulkan", .flags = SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC,
        .num_texture_formats = 1, .texture_formats = {SDL_PIXELFORMAT_RGBA32}
    }
};
#endif

