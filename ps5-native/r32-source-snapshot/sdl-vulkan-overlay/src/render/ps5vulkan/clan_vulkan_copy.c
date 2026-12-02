/* SPDX-License-Identifier: Zlib
 * SDL2 render callback slice for ClanBomber's SDL_RenderCopy command.
 * The SDL2 frontend already captures blend/color and scales the destination.
 */
#include "SDL_internal.h"
#include "clan_vulkan_copy.h"

enum { CLAN_COPY_VERTICES = 6 };

int ClanVk_QueueCopy(SDL_Renderer *renderer, SDL_RenderCommand *cmd, SDL_Texture *texture,
                     const SDL_Rect *src, const SDL_FRect *dst)
{
    if (texture->w <= 0 || texture->h <= 0 || src->w <= 0 || src->h <= 0 ||
        src->x < 0 || src->y < 0 || src->x > texture->w - src->w || src->y > texture->h - src->h) {
        return SDL_SetError("Clan Vulkan received an invalid source rectangle");
    }

    ClanVkCopyVertex *vertices = SDL_AllocateRenderVertices(renderer,
        CLAN_COPY_VERTICES * sizeof(*vertices), _Alignof(ClanVkCopyVertex), &cmd->data.draw.first);
    if (!vertices) {
        return -1;
    }

    const float x0 = dst->x, x1 = dst->x + dst->w;
    const float y0 = dst->y, y1 = dst->y + dst->h;
    const float u0 = (float)src->x / texture->w, u1 = (float)(src->x + src->w) / texture->w;
    const float v0 = (float)src->y / texture->h, v1 = (float)(src->y + src->h) / texture->h;
    const Uint8 r = cmd->data.draw.r, g = cmd->data.draw.g;
    const Uint8 b = cmd->data.draw.b, a = cmd->data.draw.a;
    const ClanVkCopyVertex corners[] = {
        { {x0, y0}, {u0, v0}, {r, g, b, a}, texture->scaleMode },
        { {x1, y0}, {u1, v0}, {r, g, b, a}, texture->scaleMode },
        { {x1, y1}, {u1, v1}, {r, g, b, a}, texture->scaleMode },
        { {x0, y1}, {u0, v1}, {r, g, b, a}, texture->scaleMode }
    };
    static const Uint8 indices[CLAN_COPY_VERTICES] = { 0, 1, 2, 0, 2, 3 };
    for (size_t i = 0; i < SDL_arraysize(indices); ++i) {
        vertices[i] = corners[indices[i]];
    }
    cmd->data.draw.count = CLAN_COPY_VERTICES;
    return 0;
}
