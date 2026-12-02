/* SPDX-License-Identifier: Zlib */
#include "SDL_internal.h"
#include <limits.h>
#include "clan_vk_frame.h"

ClanImage *ClanImage_Create(int w, int h)
{
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
        SDL_SetError("Clan Vulkan image size invalid");
        return NULL;
    }
    ClanImage *image = SDL_calloc(1, sizeof(*image));
    if (!image) {
        SDL_OutOfMemory();
        return NULL;
    }
    image->pixels = SDL_calloc((size_t)w * h, 4);
    if (!image->pixels) {
        SDL_free(image);
        SDL_OutOfMemory();
        return NULL;
    }
    image->refs = 1;
    image->w = w;
    image->h = h;
    return image;
}

void ClanImage_Release(ClanImage *image)
{
    if (!image || --image->refs != 0) {
        return;
    }
    if (image->gpu) {
        image->free_gpu(image->owner, image->gpu);
    }
    SDL_free(image->pixels);
    SDL_free(image);
}

int ClanImage_Update(ClanImage **slot, const SDL_Rect *rect, const void *pixels, int pitch)
{
    ClanImage *image = *slot;
    if (!image || !pixels || rect->x < 0 || rect->y < 0 || rect->w <= 0 || rect->h <= 0 ||
        rect->x > image->w - rect->w || rect->y > image->h - rect->h || pitch < 4 * rect->w) {
        return SDL_SetError("Clan Vulkan texture update rectangle or pitch invalid");
    }

    /* A previous SDL command-queue drain may already reference this version.
       A new upload must not change the earlier draw's texture. */
    if (image->refs > 1 || image->gpu) {
        ClanImage *replacement = ClanImage_Create(image->w, image->h);
        if (!replacement) {
            return -1;
        }
        if (rect->w != image->w || rect->h != image->h) {
            SDL_memcpy(replacement->pixels, image->pixels, (size_t)image->w * image->h * 4);
        }
        ClanImage_Release(image);
        image = *slot = replacement;
    }
    const Uint8 *src = pixels;
    Uint8 *dst = image->pixels + 4 * ((size_t)rect->y * image->w + rect->x);
    for (int y = 0; y < rect->h; ++y) {
        SDL_memcpy(dst + (size_t)y * image->w * 4, src + (size_t)y * pitch, (size_t)rect->w * 4);
    }
    return 0;
}

static void *reserve(void *array, size_t *capacity, size_t wanted, size_t stride)
{
    if (wanted <= *capacity) {
        return array;
    }
    const size_t max = SIZE_MAX / stride;
    if (wanted > max) {
        SDL_OutOfMemory();
        return NULL;
    }
    const size_t doubled = *capacity <= max / 2 ? *capacity * 2 : max;
    const size_t target = SDL_max(wanted, SDL_max(doubled, 64));
    if (target > max) {
        SDL_OutOfMemory();
        return NULL;
    }
    void *grown = SDL_realloc(array, target * stride);
    if (!grown) {
        SDL_OutOfMemory();
        return NULL;
    }
    *capacity = target;
    return grown;
}

void ClanFrame_Reset(ClanFrame *frame)
{
    for (size_t i = 0; i < frame->used_ops; ++i) {
        ClanImage_Release(frame->ops[i].image);
    }
    frame->used_ops = frame->used_vertices = 0;
}

void ClanFrame_Destroy(ClanFrame *frame)
{
    ClanFrame_Reset(frame);
    SDL_free(frame->ops);
    SDL_free(frame->vertices);
    SDL_zero(*frame);
}

static ClanOp *append_op(ClanFrame *frame)
{
    if (frame->used_ops == SIZE_MAX) {
        SDL_OutOfMemory();
        return NULL;
    }
    ClanOp *ops = reserve(frame->ops, &frame->cap_ops, frame->used_ops + 1, sizeof(*ops));
    if (!ops) {
        return NULL;
    }
    frame->ops = ops;
    ClanOp *op = &ops[frame->used_ops++];
    SDL_zero(*op);
    return op;
}

static int append_draw(ClanFrame *frame, const SDL_RenderCommand *cmd, const void *vertices,
                       size_t bytes, ClanImage *image)
{
    const size_t first = cmd->data.draw.first, count = cmd->data.draw.count;
    if (!image || !vertices || (cmd->data.draw.blend != SDL_BLENDMODE_NONE &&
        cmd->data.draw.blend != SDL_BLENDMODE_BLEND) || !count || count % 6 || count > UINT32_MAX ||
        image->refs == UINT_MAX || first > bytes || count > (bytes - first) / sizeof(ClanVkCopyVertex) ||
        count > SIZE_MAX - frame->used_vertices) {
        return SDL_SetError("Clan Vulkan SDL draw range invalid");
    }
    ClanVkCopyVertex *grown = reserve(frame->vertices, &frame->cap_vertices,
                                       frame->used_vertices + count, sizeof(*grown));
    if (!grown) {
        return -1;
    }
    frame->vertices = grown;
    ClanOp *op = append_op(frame);
    if (!op) {
        return -1;
    }
    SDL_memcpy(grown + frame->used_vertices, (const Uint8 *)vertices + first, count * sizeof(*grown));
    op->first = frame->used_vertices;
    op->count = count;
    op->viewport = frame->viewport;
    op->clip = frame->clip;
    op->clipping = frame->clipping;
    op->blend = cmd->data.draw.blend;
    op->scale = grown[op->first].scale;
    op->image = image;
    ++image->refs;
    frame->used_vertices += count;
    return 0;
}

int ClanFrame_Append(ClanFrame *frame, SDL_RenderCommand *cmd, const void *vertices,
                     size_t bytes, ClanImage *white)
{
    for (; cmd; cmd = cmd->next) {
        switch (cmd->command) {
        case SDL_RENDERCMD_NO_OP:
        case SDL_RENDERCMD_SETDRAWCOLOR: /* SDL snapshots color in each draw or clear. */
            break;
        case SDL_RENDERCMD_SETVIEWPORT:
            frame->viewport = cmd->data.viewport.rect;
            break;
        case SDL_RENDERCMD_SETCLIPRECT:
            frame->clip = cmd->data.cliprect.rect;
            frame->clipping = cmd->data.cliprect.enabled;
            break;
        case SDL_RENDERCMD_CLEAR: {
            ClanOp *op = append_op(frame);
            if (!op) {
                return -1;
            }
            op->clear = true;
            op->color = (SDL_Color){cmd->data.color.r, cmd->data.color.g, cmd->data.color.b, cmd->data.color.a};
            break;
        }
        case SDL_RENDERCMD_COPY: {
            SDL_Texture *texture = cmd->data.draw.texture;
            if (!texture || append_draw(frame, cmd, vertices, bytes, texture->driverdata) < 0) {
                return -1;
            }
            break;
        }
        case SDL_RENDERCMD_FILL_RECTS:
        case SDL_RENDERCMD_DRAW_POINTS:
            if (append_draw(frame, cmd, vertices, bytes, white) < 0) {
                return -1;
            }
            break;
        default:
            return SDL_SetError("Clan Vulkan SDL render command unsupported");
        }
    }
    return 0;
}

static ClanVkCopyVertex *allocate_quads(SDL_Renderer *renderer, SDL_RenderCommand *cmd, int count)
{
    if (count <= 0 || (size_t)count > UINT32_MAX / 6 ||
        (size_t)count > SIZE_MAX / (6 * sizeof(ClanVkCopyVertex))) {
        SDL_SetError("Clan Vulkan SDL quad count invalid");
        return NULL;
    }
    cmd->data.draw.count = (size_t)count * 6;
    return SDL_AllocateRenderVertices(renderer, cmd->data.draw.count * sizeof(ClanVkCopyVertex),
                                      _Alignof(ClanVkCopyVertex), &cmd->data.draw.first);
}

static void solid_quad(ClanVkCopyVertex *v, const SDL_RenderCommand *cmd, SDL_FRect rect)
{
    const float x = rect.x, y = rect.y, right = x + rect.w, bottom = y + rect.h;
    const SDL_Color color = {cmd->data.draw.r, cmd->data.draw.g, cmd->data.draw.b, cmd->data.draw.a};
    const float xy[][2] = {{x,y}, {right,y}, {right,bottom}, {x,y}, {right,bottom}, {x,bottom}};
    for (int i = 0; i < 6; ++i) {
        v[i] = (ClanVkCopyVertex){{xy[i][0],xy[i][1]}, {0.5f,0.5f}, {color.r,color.g,color.b,color.a}, SDL_ScaleModeNearest};
    }
}

int ClanQueue_Fill(SDL_Renderer *renderer, SDL_RenderCommand *cmd, const SDL_FRect *rects, int count)
{
    ClanVkCopyVertex *v = allocate_quads(renderer, cmd, count);
    if (!v) {
        return -1;
    }
    for (int i = 0; i < count; ++i) {
        solid_quad(v + (size_t)i * 6, cmd, rects[i]);
    }
    return 0;
}

int ClanQueue_Points(SDL_Renderer *renderer, SDL_RenderCommand *cmd, const SDL_FPoint *points, int count)
{
    ClanVkCopyVertex *v = allocate_quads(renderer, cmd, count);
    if (!v) {
        return -1;
    }
    for (int i = 0; i < count; ++i) {
        solid_quad(v + (size_t)i * 6, cmd, (SDL_FRect){points[i].x, points[i].y, 1, 1});
    }
    return 0;
}

