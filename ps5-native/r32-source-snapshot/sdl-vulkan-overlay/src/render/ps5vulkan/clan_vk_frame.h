/* SPDX-License-Identifier: Zlib */
#ifndef CLAN_VK_FRAME_H
#define CLAN_VK_FRAME_H
#include <stdbool.h>
#include "clan_vulkan_copy.h"

typedef struct ClanImage {
    unsigned refs;
    int w, h;
    Uint8 *pixels;
    void *gpu;
    void *owner;
    void (*free_gpu)(void *owner, void *gpu);
} ClanImage;

typedef struct {
    bool clear, clipping;
    SDL_Rect viewport, clip;
    SDL_Color color;
    SDL_BlendMode blend;
    SDL_ScaleMode scale;
    ClanImage *image;
    size_t first, count;
} ClanOp;

typedef struct {
    ClanOp *ops;
    size_t used_ops, cap_ops;
    ClanVkCopyVertex *vertices;
    size_t used_vertices, cap_vertices;
    bool clipping;
    SDL_Rect viewport, clip;
} ClanFrame;

ClanImage *ClanImage_Create(int w, int h);
void ClanImage_Release(ClanImage *image);
int ClanImage_Update(ClanImage **image, const SDL_Rect *rect, const void *pixels, int pitch);
int ClanFrame_Append(ClanFrame *frame, SDL_RenderCommand *commands, const void *vertices,
                     size_t bytes, ClanImage *white);
void ClanFrame_Reset(ClanFrame *frame);
void ClanFrame_Destroy(ClanFrame *frame);
int ClanQueue_Fill(SDL_Renderer *renderer, SDL_RenderCommand *cmd, const SDL_FRect *rects, int count);
int ClanQueue_Points(SDL_Renderer *renderer, SDL_RenderCommand *cmd, const SDL_FPoint *points, int count);
#endif

