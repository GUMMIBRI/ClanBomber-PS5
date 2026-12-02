/* SPDX-License-Identifier: Zlib */
#ifndef CLAN_VULKAN_COPY_H
#define CLAN_VULKAN_COPY_H
#include "SDL_sysrender.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>

typedef struct {
    float position[2];
    float uv[2];
    Uint8 color[4];
    SDL_ScaleMode scale;
} ClanVkCopyVertex;

int ClanVk_QueueCopy(SDL_Renderer *renderer, SDL_RenderCommand *cmd, SDL_Texture *texture,
                     const SDL_Rect *src, const SDL_FRect *dst);

#endif

