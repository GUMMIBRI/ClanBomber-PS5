/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2024 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/
/*
 * Altered ClanBomber SDL2 native-title bridge. Static ICD loading follows the
 * retained CPE Zlib SDL3 PS5 hook based on griches/PS5_DevilutionX
 * 4dc807484de4bd1c1020da3d7d67a886c9dd6c3a. SDL2 video callbacks, display
 * surface selection and VideoOut state are retained from PacBrew SDL2.
 */
#include "../../SDL_internal.h"

#if defined(SDL_VIDEO_VULKAN) && defined(SDL_VIDEO_DRIVER_PS5)
#include "SDL_ps5video.h"
#include "SDL_ps5vulkan.h"

extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vk_icdGetInstanceProcAddr(VkInstance instance, const char *name);
extern SDL_bool ClanVk_DisplaySurface(void *get, VkInstance instance, VkSurfaceKHR *surface,
                                       VkExtent2D *extent, Uint32 *millihertz);
extern void ClanVk_UseGPUOutputMode(_THIS, int width, int height, int refresh);
static VkExtent2D selected_extent;
static Uint32 selected_rate;

int PS5_Vulkan_LoadLibrary(_THIS, const char *path)
{
    if (_this->vulkan_config.vkGetInstanceProcAddr) {
        return SDL_SetError("Static PS5 Vulkan already loaded");
    }
    if (path && *path && SDL_strcmp(path, "radv") != 0) {
        return SDL_SetError("PS5 Vulkan accepts only the statically linked RADV driver");
    }

    PFN_vkEnumerateInstanceExtensionProperties enumerate =
        (PFN_vkEnumerateInstanceExtensionProperties)vk_icdGetInstanceProcAddr(
            VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    if (!enumerate || !vk_icdGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance")) {
        return SDL_SetError("Static PS5 RADV entry points unavailable");
    }

    Uint32 count = 0;
    VkExtensionProperties *extensions = SDL_Vulkan_CreateInstanceExtensionsList(enumerate, &count);
    if (!extensions) {
        return -1;
    }
    SDL_bool surface = SDL_FALSE, display = SDL_FALSE;
    for (Uint32 i = 0; i < count; ++i) {
        if (SDL_strcmp(extensions[i].extensionName, VK_KHR_SURFACE_EXTENSION_NAME) == 0) {
            surface = SDL_TRUE;
        } else if (SDL_strcmp(extensions[i].extensionName, VK_KHR_DISPLAY_EXTENSION_NAME) == 0) {
            display = SDL_TRUE;
        }
    }
    SDL_free(extensions);
    if (!surface || !display) {
        return SDL_SetError("Static PS5 RADV requires VK_KHR_surface and VK_KHR_display");
    }

    const char *names[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME };
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    VkInstanceCreateInfo info = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    app.apiVersion = VK_API_VERSION_1_0;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = SDL_arraysize(names);
    info.ppEnabledExtensionNames = names;
    PFN_vkCreateInstance create = (PFN_vkCreateInstance)
        vk_icdGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
    VkInstance instance = VK_NULL_HANDLE;
    VkResult result = create(&info, NULL, &instance);
    if (result != VK_SUCCESS) {
        return SDL_SetError("Static RADV display probe vkCreateInstance=%d", (int)result);
    }
    PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)
        vk_icdGetInstanceProcAddr(instance, "vkDestroyInstance");
    /* Native RADV opens VideoOut while enumerating the advertised display modes. */
    PS5_VideoOut_Release(_this);
    VkExtent2D extent = {0};
    Uint32 rate = 0;
    SDL_bool found = ClanVk_DisplaySurface((void *)vk_icdGetInstanceProcAddr, instance, NULL, &extent, &rate);
    if (destroy) destroy(instance, NULL);
    if (!destroy || !found || !extent.width || !extent.height || !rate ||
        extent.width > 16384 || extent.height > 16384) {
        return SDL_SetError("Static RADV display mode query failed");
    }

    selected_extent = extent;
    selected_rate = rate;
    ClanVk_UseGPUOutputMode(_this, (int)extent.width, (int)extent.height, (int)((rate + 500) / 1000));
    SDL_LogInfo(SDL_LOG_CATEGORY_VIDEO, "Clan static RADV mode=%ux%u refresh_millihertz=%u",
                extent.width, extent.height, rate);
    _this->vulkan_config.vkGetInstanceProcAddr = (void *)vk_icdGetInstanceProcAddr;
    _this->vulkan_config.vkEnumerateInstanceExtensionProperties = (void *)enumerate;
    SDL_strlcpy(_this->vulkan_config.loader_path, "radv",
                sizeof(_this->vulkan_config.loader_path));
    return 0;
}

void PS5_Vulkan_UnloadLibrary(_THIS)
{
    _this->vulkan_config.vkGetInstanceProcAddr = NULL;
    _this->vulkan_config.vkEnumerateInstanceExtensionProperties = NULL;
    _this->vulkan_config.loader_path[0] = '\0';
}

SDL_bool PS5_Vulkan_GetInstanceExtensions(_THIS, SDL_Window *window,
                                         unsigned *count, const char **names)
{
    static const char *const extensions[] = {
        VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME
    };
    (void)window;
    if (!_this->vulkan_config.vkGetInstanceProcAddr) {
        SDL_SetError("Static PS5 Vulkan is not loaded");
        return SDL_FALSE;
    }
    return SDL_Vulkan_GetInstanceExtensions_Helper(count, names, SDL_arraysize(extensions), extensions);
}

SDL_bool PS5_Vulkan_CreateSurface(_THIS, SDL_Window *window,
                                  VkInstance instance, VkSurfaceKHR *surface)
{
    if (!_this->vulkan_config.vkGetInstanceProcAddr || !window || !surface) {
        SDL_SetError("PS5 Vulkan surface requested without a loaded static driver");
        return SDL_FALSE;
    }
    VkExtent2D extent = {0};
    Uint32 rate = 0;
    if (!ClanVk_DisplaySurface(_this->vulkan_config.vkGetInstanceProcAddr, instance, surface, &extent, &rate)) {
        return SDL_FALSE;
    }
    if (extent.width != selected_extent.width || extent.height != selected_extent.height ||
        rate != selected_rate || (Uint32)window->w != extent.width || (Uint32)window->h != extent.height) {
        PFN_vkGetInstanceProcAddr get = (PFN_vkGetInstanceProcAddr)_this->vulkan_config.vkGetInstanceProcAddr;
        PFN_vkDestroySurfaceKHR destroy = (PFN_vkDestroySurfaceKHR)get(instance, "vkDestroySurfaceKHR");
        if (destroy) destroy(instance, *surface, NULL);
        *surface = VK_NULL_HANDLE;
        SDL_SetError("RADV display mode changed after startup");
        return SDL_FALSE;
    }
    return SDL_TRUE;
}
#endif
