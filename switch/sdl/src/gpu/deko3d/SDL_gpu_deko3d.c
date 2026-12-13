/*
  SDL_GPU on deko3d, the Nintendo Switch's homebrew graphics API (devkitPro).

  Part of GT4 Revisited's Switch port: switch/sdl in that repository holds this file and the
  patch that adds it to devkitPro's Switch port of SDL 3.4 (switch/build.sh applies both).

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

// What it covers: graphics pipelines, render and copy passes, blits, mipmaps, downloads, fences
// and one window's swapchain. Not covered: compute, storage textures and buffers, indirect
// draws (their entry points log once and do nothing).
//
// Shaders are DKSH modules (uam's output) passed as SDL_GPU_SHADERFORMAT_PRIVATE. A shader's
// uniform block N of a stage is deko3d's uniform buffer N of that stage, and its sampler N the
// stage's texture N: Vulkan GLSL's "set" is dropped and "binding" kept.
//
// Conventions are SDL_GPU's own, which are deko3d's defaults: clip space y up, depth 0..1,
// render targets stored top row first.
//
// How deko3d differs from the APIs SDL_GPU was shaped on, and what this file does about it:
//  - No pipeline objects: a pipeline is the state structs, bound one by one when it is bound.
//  - State lives in the queue, not in a command list, so every command buffer sets all the
//    state it draws with (targets, viewport, pipeline, textures, uniform buffers).
//  - Textures and samplers are bound by index into two descriptor tables, kept device wide.
//    A write to a table is followed by a descriptor cache invalidation in the command buffers
//    that draw next.
//  - The GPU caches texture data: a barrier follows every render pass, blit and upload.
//  - Memory comes in blocks of whole pages; a small allocator hands out ranges of big blocks.
//  - A resource is freed when the queue has finished every command buffer that could name it.

#include "SDL_internal.h"

#ifdef SDL_GPU_PRIVATE

#include <deko3d.h>
#include <switch.h>

#include "../SDL_sysgpu.h"

#define DEKO_IMAGE_BLOCK_SIZE   (32u << 20)
#define DEKO_DATA_BLOCK_SIZE    (8u << 20)
#define DEKO_CODE_BLOCK_SIZE    (4u << 20)
#define DEKO_CMD_CHUNK_SIZE     (256u << 10)
#define DEKO_UNIFORM_CHUNK_SIZE (512u << 10)
#define DEKO_MAX_IMAGES         8192
#define DEKO_MAX_SAMPLERS       1024
#define DEKO_SWAPCHAIN_IMAGES   3
#define DEKO_MAX_IN_FLIGHT      16
#define DEKO_WINDOW_PROPERTY    "SDL.internal.gpu.deko3d.window"

#define DEKO_ALIGN(v, a) (((v) + ((a) - 1)) & ~((a) - 1))

// Memory

typedef struct DekoRange
{
    Uint32 offset;
    Uint32 size;
} DekoRange;

typedef struct DekoBlock
{
    DkMemBlock mem;
    Uint8 *cpu;
    DkGpuAddr gpu;
    Uint32 size;   // the part ranges are handed out of
    Uint32 used;
    DekoRange *free;
    Uint32 num_free;
    Uint32 cap_free;
} DekoBlock;

typedef struct DekoPool
{
    Uint32 flags;
    Uint32 block_size;
    Uint32 tail; // bytes at a block's end nothing may be placed in
    DekoBlock **blocks;
    Uint32 num_blocks;
    Uint32 cap_blocks;
} DekoPool;

typedef struct DekoAlloc
{
    DekoBlock *block;
    Uint32 offset;
    Uint32 size;
} DekoAlloc;

// Objects

typedef struct DekoRenderer DekoRenderer;

typedef struct DekoTexture
{
    TextureCommonHeader header;
    DkImage image;
    DekoAlloc mem;
    Sint32 descriptor; // index in the image descriptor table, -1: not sampled
    bool layered;
    bool blittable; // (the 2D engine: blits, resolves, mipmaps)
    bool is_depth;
} DekoTexture;

typedef struct DekoBuffer
{
    DekoAlloc mem;
    Uint32 size;
    bool used; // a command buffer names this memory
} DekoBuffer;

typedef struct DekoSampler
{
    Sint32 descriptor;
} DekoSampler;

typedef struct DekoShader
{
    DkShader shader;
    DekoAlloc code;
    SDL_GPUShaderStage stage;
    Uint32 num_samplers;
    Uint32 num_uniform_buffers;
    SDL_AtomicInt refs;
} DekoShader;

typedef struct DekoPipeline
{
    GraphicsPipelineCommonHeader header;
    DekoShader *vertex;
    DekoShader *fragment;
    DkPrimitive primitive;
    DkRasterizerState rasterizer;
    DkMultisampleState multisample;
    Uint32 sample_mask;
    DkColorState color;
    DkColorWriteState color_write;
    DkBlendState blend[MAX_COLOR_TARGET_BINDINGS];
    Uint32 num_targets;
    DkDepthStencilState depth_stencil;
    Uint8 stencil_compare_mask;
    Uint8 stencil_write_mask;
    float depth_bias_constant;
    float depth_bias_clamp;
    float depth_bias_slope;
    DkVtxAttribState attribs[MAX_VERTEX_ATTRIBUTES];
    Uint32 num_attribs;
    DkVtxBufferState buffers[MAX_VERTEX_BUFFERS];
    Uint32 num_buffers;
} DekoPipeline;

typedef struct DekoFence
{
    DkFence fence;
    SDL_AtomicInt refs;
} DekoFence;

typedef struct DekoWindowData
{
    SDL_Window *window;
    DkSwapchain swapchain;
    DekoTexture *textures[DEKO_SWAPCHAIN_IMAGES];
    Uint32 width;
    Uint32 height;
    SDL_GPUSwapchainComposition composition;
    SDL_GPUPresentMode present_mode;
    bool recreate;
    int acquired; // the image slot a command buffer holds, -1: none
    DekoFence *present_fences[MAX_FRAMES_IN_FLIGHT];
    Uint32 num_present_fences;
} DekoWindowData;

typedef struct DekoUniformSlot
{
    DkGpuAddr addr;
    Uint32 size;
    bool dirty;
} DekoUniformSlot;

typedef struct DekoResolve
{
    DekoTexture *source;
    Uint32 source_mip;
    Uint32 source_layer;
    DekoTexture *target;
    Uint32 target_mip;
    Uint32 target_layer;
} DekoResolve;

typedef struct DekoCommandBuffer
{
    CommandBufferCommonHeader common;
    DekoRenderer *renderer;
    DkCmdBuf cmdbuf;

    DekoAlloc *cmd_chunks;
    Uint32 num_cmd_chunks;
    Uint32 cap_cmd_chunks;

    DekoAlloc *uniform_chunks;
    Uint32 num_uniform_chunks;
    Uint32 cap_uniform_chunks;
    Uint32 uniform_chunk; // the chunk being filled
    Uint32 uniform_offset;

    DekoPipeline *pipeline;
    DekoUniformSlot uniforms[2][MAX_UNIFORM_BUFFERS_PER_STAGE]; // vertex, fragment
    Uint8 stencil_reference;
    Uint32 descriptor_generation;

    DekoResolve resolves[MAX_COLOR_TARGET_BINDINGS];
    Uint32 num_resolves;

    DekoWindowData *present_windows[MAX_PRESENT_COUNT];
    Uint32 num_present_windows;

    bool downloads; // the fence flushes the GPU's caches: the CPU reads what it wrote
    DekoFence *fence;
    Uint64 acquire_id; // counts the command buffers handed out
} DekoCommandBuffer;

typedef enum DekoDeferredKind
{
    DEKO_DEFERRED_DATA,
    DEKO_DEFERRED_IMAGE,
    DEKO_DEFERRED_CODE,
    DEKO_DEFERRED_IMAGE_DESCRIPTOR,
    DEKO_DEFERRED_SAMPLER_DESCRIPTOR
} DekoDeferredKind;

typedef struct DekoDeferred
{
    DekoDeferredKind kind;
    DekoAlloc alloc;
    Sint32 descriptor;
    Uint64 serial; // the last command buffer handed out before the release: none after it names the resource
    Uint64 ticks;  // when it was released (ms), and how many frames had been presented then
    Uint64 presents;
} DekoDeferred;

struct DekoRenderer
{
    DkDevice device;
    DkQueue queue;
    SDL_Mutex *lock;
    SDL_PropertiesID props;
    bool debug;

    DekoPool image_pool;
    DekoPool data_pool;
    DekoPool code_pool;

    DekoAlloc image_descriptors;
    DekoAlloc sampler_descriptors;
    Sint32 *free_images;
    Uint32 num_free_images;
    Sint32 *free_samplers;
    Uint32 num_free_samplers;
    Uint32 descriptor_generation;

    DekoCommandBuffer **free_command_buffers;
    Uint32 num_free_command_buffers;
    Uint32 cap_free_command_buffers;
    DekoCommandBuffer **in_flight;
    Uint32 num_in_flight;
    Uint32 cap_in_flight;
    DekoCommandBuffer **active; // acquired, neither submitted nor cancelled
    Uint32 num_active;
    Uint32 cap_active;
    Uint64 acquire_counter;

    DekoDeferred *deferred;
    Uint32 num_deferred;
    Uint32 cap_deferred;

    DekoWindowData *window;
    Uint32 allowed_frames_in_flight;
    Uint64 presents; // frames presented
};

// Logging

static void DEKO_DebugCallback(void *userdata, const char *context, DkResult result, const char *message)
{
    (void)userdata;
    SDL_LogError(SDL_LOG_CATEGORY_GPU, "deko3d: %s: result %d%s%s", context ? context : "?", (int)result,
                 message ? ": " : "", message ? message : "");
}

#define DEKO_UNSUPPORTED(what)                                                              \
    do {                                                                                    \
        static bool logged;                                                                 \
        if (!logged) {                                                                      \
            logged = true;                                                                  \
            SDL_LogError(SDL_LOG_CATEGORY_GPU, "deko3d: " what " is not supported");        \
        }                                                                                   \
    } while (0)

// Memory pools

static void DEKO_BlockInsertFree(DekoBlock *block, Uint32 offset, Uint32 size)
{
    Uint32 i = 0;
    while (i < block->num_free && block->free[i].offset < offset) {
        i += 1;
    }
    // Joined to the range before it, the one after it, or both.
    const bool joins_prev = i > 0 && block->free[i - 1].offset + block->free[i - 1].size == offset;
    const bool joins_next = i < block->num_free && offset + size == block->free[i].offset;
    if (joins_prev && joins_next) {
        block->free[i - 1].size += size + block->free[i].size;
        SDL_memmove(&block->free[i], &block->free[i + 1], (block->num_free - i - 1) * sizeof(DekoRange));
        block->num_free -= 1;
    } else if (joins_prev) {
        block->free[i - 1].size += size;
    } else if (joins_next) {
        block->free[i].offset = offset;
        block->free[i].size += size;
    } else {
        EXPAND_ARRAY_IF_NEEDED(block->free, DekoRange, block->num_free + 1, block->cap_free, block->cap_free * 2 + 8);
        SDL_memmove(&block->free[i + 1], &block->free[i], (block->num_free - i) * sizeof(DekoRange));
        block->free[i].offset = offset;
        block->free[i].size = size;
        block->num_free += 1;
    }
}

static bool DEKO_BlockAlloc(DekoBlock *block, Uint32 size, Uint32 align, DekoAlloc *out)
{
    for (Uint32 i = 0; i < block->num_free; i += 1) {
        const DekoRange range = block->free[i];
        const Uint32 start = DEKO_ALIGN(range.offset, align);
        const Uint32 pad = start - range.offset;
        if (range.size < pad || range.size - pad < size) {
            continue;
        }
        const Uint32 end = start + size;
        const Uint32 range_end = range.offset + range.size;
        SDL_memmove(&block->free[i], &block->free[i + 1], (block->num_free - i - 1) * sizeof(DekoRange));
        block->num_free -= 1;
        if (pad) {
            DEKO_BlockInsertFree(block, range.offset, pad);
        }
        if (end < range_end) {
            DEKO_BlockInsertFree(block, end, range_end - end);
        }
        block->used += size;
        out->block = block;
        out->offset = start;
        out->size = size;
        return true;
    }
    return false;
}

static DekoBlock *DEKO_PoolAddBlock(DekoRenderer *renderer, DekoPool *pool, Uint32 min_size)
{
    Uint32 size = pool->block_size;
    if (min_size + pool->tail > size) {
        size = DEKO_ALIGN(min_size + pool->tail, DK_MEMBLOCK_ALIGNMENT);
    }
    DkMemBlockMaker maker;
    dkMemBlockMakerDefaults(&maker, renderer->device, size);
    maker.flags = pool->flags;
    DkMemBlock mem = dkMemBlockCreate(&maker);
    if (!mem) {
        return NULL;
    }
    DekoBlock *block = (DekoBlock *)SDL_calloc(1, sizeof(DekoBlock));
    if (!block) {
        dkMemBlockDestroy(mem);
        return NULL;
    }
    block->mem = mem;
    block->cpu = (pool->flags & DkMemBlockFlags_CpuAccessMask) ? (Uint8 *)dkMemBlockGetCpuAddr(mem) : NULL;
    block->gpu = dkMemBlockGetGpuAddr(mem);
    block->size = size - pool->tail;
    DEKO_BlockInsertFree(block, 0, block->size);
    EXPAND_ARRAY_IF_NEEDED(pool->blocks, DekoBlock *, pool->num_blocks + 1, pool->cap_blocks, pool->cap_blocks * 2 + 4);
    pool->blocks[pool->num_blocks] = block;
    pool->num_blocks += 1;
    return block;
}

// (With the renderer's lock held.)
static bool DEKO_PoolAlloc(DekoRenderer *renderer, DekoPool *pool, Uint32 size, Uint32 align, DekoAlloc *out)
{
    if (align < 4) {
        align = 4;
    }
    size = DEKO_ALIGN(size ? size : 1, align);
    for (Uint32 i = 0; i < pool->num_blocks; i += 1) {
        if (DEKO_BlockAlloc(pool->blocks[i], size, align, out)) {
            return true;
        }
    }
    DekoBlock *block = DEKO_PoolAddBlock(renderer, pool, size + align);
    if (!block || !DEKO_BlockAlloc(block, size, align, out)) {
        SDL_SetError("deko3d: out of memory (%u bytes)", (unsigned)size);
        return false;
    }
    return true;
}

// (With the renderer's lock held, and the GPU done with the range.)
static void DEKO_PoolFree(DekoPool *pool, DekoAlloc *alloc)
{
    DekoBlock *block = alloc->block;
    if (!block) {
        return;
    }
    DEKO_BlockInsertFree(block, alloc->offset, alloc->size);
    block->used -= alloc->size;
    alloc->block = NULL;
    if (block->used == 0 && pool->num_blocks > 1) {
        // An empty block goes back to the system (the first one stays).
        for (Uint32 i = 1; i < pool->num_blocks; i += 1) {
            if (pool->blocks[i] == block) {
                pool->blocks[i] = pool->blocks[pool->num_blocks - 1];
                pool->num_blocks -= 1;
                dkMemBlockDestroy(block->mem);
                SDL_free(block->free);
                SDL_free(block);
                break;
            }
        }
    }
}

static void DEKO_PoolDestroy(DekoPool *pool)
{
    for (Uint32 i = 0; i < pool->num_blocks; i += 1) {
        dkMemBlockDestroy(pool->blocks[i]->mem);
        SDL_free(pool->blocks[i]->free);
        SDL_free(pool->blocks[i]);
    }
    SDL_free(pool->blocks);
    SDL_zerop(pool);
}

static inline DkGpuAddr DEKO_GpuAddr(const DekoAlloc *alloc)
{
    return alloc->block->gpu + alloc->offset;
}

static inline Uint8 *DEKO_CpuAddr(const DekoAlloc *alloc)
{
    return alloc->block->cpu + alloc->offset;
}

// Deferred frees and finished command buffers

static void DEKO_RecycleCommandBuffer(DekoRenderer *renderer, DekoCommandBuffer *cb);

static void DEKO_ReleaseFenceRef(DekoFence *fence)
{
    if (fence && SDL_AtomicDecRef(&fence->refs)) {
        SDL_free(fence);
    }
}

static void DEKO_FreeDeferred(DekoRenderer *renderer, DekoDeferred *item)
{
    switch (item->kind) {
    case DEKO_DEFERRED_DATA:
        DEKO_PoolFree(&renderer->data_pool, &item->alloc);
        break;
    case DEKO_DEFERRED_IMAGE:
        DEKO_PoolFree(&renderer->image_pool, &item->alloc);
        break;
    case DEKO_DEFERRED_CODE:
        DEKO_PoolFree(&renderer->code_pool, &item->alloc);
        break;
    case DEKO_DEFERRED_IMAGE_DESCRIPTOR:
        renderer->free_images[renderer->num_free_images++] = item->descriptor;
        break;
    case DEKO_DEFERRED_SAMPLER_DESCRIPTOR:
        renderer->free_samplers[renderer->num_free_samplers++] = item->descriptor;
        break;
    }
}

// Takes finished command buffers off the list and frees what only they could name.
// (With the renderer's lock held.)
static void DEKO_Collect(DekoRenderer *renderer)
{
    Uint32 done = 0;
    while (done < renderer->num_in_flight &&
           dkFenceWait(&renderer->in_flight[done]->fence->fence, 0) == DkResult_Success) {
        DEKO_RecycleCommandBuffer(renderer, renderer->in_flight[done]);
        done += 1;
    }
    if (done) {
        SDL_memmove(&renderer->in_flight[0], &renderer->in_flight[done],
                    (renderer->num_in_flight - done) * sizeof(DekoCommandBuffer *));
        renderer->num_in_flight -= done;
    }
    if (renderer->num_deferred == 0) {
        return;
    }
    // The oldest command buffer still recording or with the GPU: what was released before it
    // was handed out, nothing names any more.
    Uint64 oldest = SDL_MAX_UINT64;
    for (Uint32 i = 0; i < renderer->num_in_flight; i += 1) {
        oldest = SDL_min(oldest, renderer->in_flight[i]->acquire_id);
    }
    for (Uint32 i = 0; i < renderer->num_active; i += 1) {
        oldest = SDL_min(oldest, renderer->active[i]->acquire_id);
    }
    // A fence is released by the 3D engine, and a buffer copy runs on the copy engine: nothing
    // says the copy has ended when the fence of its command buffer has. So buffer memory (not a
    // texture's, nor a descriptor: a load makes and drops many, and their count is small) also waits a few
    // frames (or, with nothing presented, a tenth of a second) before another use: a transfer
    // buffer written again too early gave the copy another upload's bytes (a posed figure drawn
    // as spikes on the console; an emulator copies at once and never shows it).
    const Uint64 now = SDL_GetTicks();
    Uint32 kept = 0;
    for (Uint32 i = 0; i < renderer->num_deferred; i += 1) {
        const DekoDeferred *d = &renderer->deferred[i];
        const bool aged = d->kind != DEKO_DEFERRED_DATA || renderer->presents - d->presents >= 3 || now - d->ticks >= 100;
        if (d->serial < oldest && aged) {
            DEKO_FreeDeferred(renderer, &renderer->deferred[i]);
        } else {
            renderer->deferred[kept++] = renderer->deferred[i];
        }
    }
    renderer->num_deferred = kept;
}

// (With the renderer's lock held.)
static void DEKO_Defer(DekoRenderer *renderer, DekoDeferredKind kind, const DekoAlloc *alloc, Sint32 descriptor)
{
    DekoDeferred item;
    SDL_zero(item);
    item.kind = kind;
    if (alloc) {
        if (!alloc->block) {
            return;
        }
        item.alloc = *alloc;
    }
    item.descriptor = descriptor;
    item.serial = renderer->acquire_counter;
    item.ticks = SDL_GetTicks();
    item.presents = renderer->presents;
    if (kind != DEKO_DEFERRED_DATA && renderer->num_active == 0 && renderer->num_in_flight == 0) {
        DEKO_FreeDeferred(renderer, &item);
        return;
    }
    EXPAND_ARRAY_IF_NEEDED(renderer->deferred, DekoDeferred, renderer->num_deferred + 1, renderer->cap_deferred,
                           renderer->cap_deferred * 2 + 64);
    renderer->deferred[renderer->num_deferred++] = item;
}

// Formats and state

static DkImageFormat DEKO_ImageFormat(SDL_GPUTextureFormat format)
{
    switch (format) {
    case SDL_GPU_TEXTUREFORMAT_A8_UNORM: return DkImageFormat_R8_Unorm;
    case SDL_GPU_TEXTUREFORMAT_R8_UNORM: return DkImageFormat_R8_Unorm;
    case SDL_GPU_TEXTUREFORMAT_R8G8_UNORM: return DkImageFormat_RG8_Unorm;
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM: return DkImageFormat_RGBA8_Unorm;
    case SDL_GPU_TEXTUREFORMAT_R16_UNORM: return DkImageFormat_R16_Unorm;
    case SDL_GPU_TEXTUREFORMAT_R16G16_UNORM: return DkImageFormat_RG16_Unorm;
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM: return DkImageFormat_RGBA16_Unorm;
    case SDL_GPU_TEXTUREFORMAT_R10G10B10A2_UNORM: return DkImageFormat_RGB10A2_Unorm;
    case SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM: return DkImageFormat_RGB565_Unorm;
    case SDL_GPU_TEXTUREFORMAT_B5G5R5A1_UNORM: return DkImageFormat_RGB5A1_Unorm;
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM: return DkImageFormat_BGRA8_Unorm;
    case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM: return DkImageFormat_RGBA_BC1;
    case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM: return DkImageFormat_RGBA_BC2;
    case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM: return DkImageFormat_RGBA_BC3;
    case SDL_GPU_TEXTUREFORMAT_BC4_R_UNORM: return DkImageFormat_R_BC4_Unorm;
    case SDL_GPU_TEXTUREFORMAT_BC5_RG_UNORM: return DkImageFormat_RG_BC5_Unorm;
    case SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM: return DkImageFormat_RGBA_BC7_Unorm;
    case SDL_GPU_TEXTUREFORMAT_BC6H_RGB_FLOAT: return DkImageFormat_RGBA_BC6H_SF16_Float;
    case SDL_GPU_TEXTUREFORMAT_BC6H_RGB_UFLOAT: return DkImageFormat_RGBA_BC6H_UF16_Float;
    case SDL_GPU_TEXTUREFORMAT_R8_SNORM: return DkImageFormat_R8_Snorm;
    case SDL_GPU_TEXTUREFORMAT_R8G8_SNORM: return DkImageFormat_RG8_Snorm;
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_SNORM: return DkImageFormat_RGBA8_Snorm;
    case SDL_GPU_TEXTUREFORMAT_R16_SNORM: return DkImageFormat_R16_Snorm;
    case SDL_GPU_TEXTUREFORMAT_R16G16_SNORM: return DkImageFormat_RG16_Snorm;
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_SNORM: return DkImageFormat_RGBA16_Snorm;
    case SDL_GPU_TEXTUREFORMAT_R16_FLOAT: return DkImageFormat_R16_Float;
    case SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT: return DkImageFormat_RG16_Float;
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT: return DkImageFormat_RGBA16_Float;
    case SDL_GPU_TEXTUREFORMAT_R32_FLOAT: return DkImageFormat_R32_Float;
    case SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT: return DkImageFormat_RG32_Float;
    case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT: return DkImageFormat_RGBA32_Float;
    case SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT: return DkImageFormat_RG11B10_Float;
    case SDL_GPU_TEXTUREFORMAT_R8_UINT: return DkImageFormat_R8_Uint;
    case SDL_GPU_TEXTUREFORMAT_R8G8_UINT: return DkImageFormat_RG8_Uint;
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UINT: return DkImageFormat_RGBA8_Uint;
    case SDL_GPU_TEXTUREFORMAT_R16_UINT: return DkImageFormat_R16_Uint;
    case SDL_GPU_TEXTUREFORMAT_R16G16_UINT: return DkImageFormat_RG16_Uint;
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UINT: return DkImageFormat_RGBA16_Uint;
    case SDL_GPU_TEXTUREFORMAT_R32_UINT: return DkImageFormat_R32_Uint;
    case SDL_GPU_TEXTUREFORMAT_R32G32_UINT: return DkImageFormat_RG32_Uint;
    case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_UINT: return DkImageFormat_RGBA32_Uint;
    case SDL_GPU_TEXTUREFORMAT_R8_INT: return DkImageFormat_R8_Sint;
    case SDL_GPU_TEXTUREFORMAT_R8G8_INT: return DkImageFormat_RG8_Sint;
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_INT: return DkImageFormat_RGBA8_Sint;
    case SDL_GPU_TEXTUREFORMAT_R16_INT: return DkImageFormat_R16_Sint;
    case SDL_GPU_TEXTUREFORMAT_R16G16_INT: return DkImageFormat_RG16_Sint;
    case SDL_GPU_TEXTUREFORMAT_R16G16B16A16_INT: return DkImageFormat_RGBA16_Sint;
    case SDL_GPU_TEXTUREFORMAT_R32_INT: return DkImageFormat_R32_Sint;
    case SDL_GPU_TEXTUREFORMAT_R32G32_INT: return DkImageFormat_RG32_Sint;
    case SDL_GPU_TEXTUREFORMAT_R32G32B32A32_INT: return DkImageFormat_RGBA32_Sint;
    case SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB: return DkImageFormat_RGBA8_Unorm_sRGB;
    case SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM_SRGB: return DkImageFormat_BGRA8_Unorm_sRGB;
    case SDL_GPU_TEXTUREFORMAT_BC1_RGBA_UNORM_SRGB: return DkImageFormat_RGBA_BC1_sRGB;
    case SDL_GPU_TEXTUREFORMAT_BC2_RGBA_UNORM_SRGB: return DkImageFormat_RGBA_BC2_sRGB;
    case SDL_GPU_TEXTUREFORMAT_BC3_RGBA_UNORM_SRGB: return DkImageFormat_RGBA_BC3_sRGB;
    case SDL_GPU_TEXTUREFORMAT_BC7_RGBA_UNORM_SRGB: return DkImageFormat_RGBA_BC7_Unorm_sRGB;
    case SDL_GPU_TEXTUREFORMAT_D16_UNORM: return DkImageFormat_Z16;
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM: return DkImageFormat_Z24X8;
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT: return DkImageFormat_ZF32;
    case SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT: return DkImageFormat_Z24S8;
    case SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT: return DkImageFormat_ZF32_X24S8;
    default: return DkImageFormat_None;
    }
}

static DkBlendFactor DEKO_BlendFactor(SDL_GPUBlendFactor factor)
{
    switch (factor) {
    case SDL_GPU_BLENDFACTOR_ZERO: return DkBlendFactor_Zero;
    case SDL_GPU_BLENDFACTOR_ONE: return DkBlendFactor_One;
    case SDL_GPU_BLENDFACTOR_SRC_COLOR: return DkBlendFactor_SrcColor;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR: return DkBlendFactor_InvSrcColor;
    case SDL_GPU_BLENDFACTOR_DST_COLOR: return DkBlendFactor_DstColor;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR: return DkBlendFactor_InvDstColor;
    case SDL_GPU_BLENDFACTOR_SRC_ALPHA: return DkBlendFactor_SrcAlpha;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA: return DkBlendFactor_InvSrcAlpha;
    case SDL_GPU_BLENDFACTOR_DST_ALPHA: return DkBlendFactor_DstAlpha;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA: return DkBlendFactor_InvDstAlpha;
    case SDL_GPU_BLENDFACTOR_CONSTANT_COLOR: return DkBlendFactor_ConstColor;
    case SDL_GPU_BLENDFACTOR_ONE_MINUS_CONSTANT_COLOR: return DkBlendFactor_InvConstColor;
    case SDL_GPU_BLENDFACTOR_SRC_ALPHA_SATURATE: return DkBlendFactor_SrcAlphaSaturate;
    default: return DkBlendFactor_One;
    }
}

// (SDL_GPU's blend, compare and stencil operations count as deko3d's do, from 1.)
static DkBlendOp DEKO_BlendOp(SDL_GPUBlendOp op)
{
    return (op >= SDL_GPU_BLENDOP_ADD && op <= SDL_GPU_BLENDOP_MAX) ? (DkBlendOp)op : DkBlendOp_Add;
}

static DkCompareOp DEKO_CompareOp(SDL_GPUCompareOp op)
{
    return (op >= SDL_GPU_COMPAREOP_NEVER && op <= SDL_GPU_COMPAREOP_ALWAYS) ? (DkCompareOp)op : DkCompareOp_Always;
}

static DkStencilOp DEKO_StencilOp(SDL_GPUStencilOp op)
{
    return (op >= SDL_GPU_STENCILOP_KEEP && op <= SDL_GPU_STENCILOP_DECREMENT_AND_WRAP) ? (DkStencilOp)op : DkStencilOp_Keep;
}

static DkWrapMode DEKO_WrapMode(SDL_GPUSamplerAddressMode mode)
{
    switch (mode) {
    case SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT: return DkWrapMode_MirroredRepeat;
    case SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE: return DkWrapMode_ClampToEdge;
    default: return DkWrapMode_Repeat;
    }
}

static DkMsMode DEKO_MsMode(SDL_GPUSampleCount count)
{
    switch (count) {
    case SDL_GPU_SAMPLECOUNT_2: return DkMsMode_2x;
    case SDL_GPU_SAMPLECOUNT_4: return DkMsMode_4x;
    case SDL_GPU_SAMPLECOUNT_8: return DkMsMode_8x;
    default: return DkMsMode_1x;
    }
}

static bool DEKO_VertexFormat(SDL_GPUVertexElementFormat format, DkVtxAttribSize *size, DkVtxAttribType *type)
{
    switch (format) {
    case SDL_GPU_VERTEXELEMENTFORMAT_INT: *size = DkVtxAttribSize_1x32, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_INT2: *size = DkVtxAttribSize_2x32, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_INT3: *size = DkVtxAttribSize_3x32, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_INT4: *size = DkVtxAttribSize_4x32, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT: *size = DkVtxAttribSize_1x32, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT2: *size = DkVtxAttribSize_2x32, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT3: *size = DkVtxAttribSize_3x32, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UINT4: *size = DkVtxAttribSize_4x32, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT: *size = DkVtxAttribSize_1x32, *type = DkVtxAttribType_Float; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2: *size = DkVtxAttribSize_2x32, *type = DkVtxAttribType_Float; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3: *size = DkVtxAttribSize_3x32, *type = DkVtxAttribType_Float; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4: *size = DkVtxAttribSize_4x32, *type = DkVtxAttribType_Float; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE2: *size = DkVtxAttribSize_2x8, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4: *size = DkVtxAttribSize_4x8, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE2: *size = DkVtxAttribSize_2x8, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4: *size = DkVtxAttribSize_4x8, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE2_NORM: *size = DkVtxAttribSize_2x8, *type = DkVtxAttribType_Snorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_BYTE4_NORM: *size = DkVtxAttribSize_4x8, *type = DkVtxAttribType_Snorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE2_NORM: *size = DkVtxAttribSize_2x8, *type = DkVtxAttribType_Unorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM: *size = DkVtxAttribSize_4x8, *type = DkVtxAttribType_Unorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT2: *size = DkVtxAttribSize_2x16, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT4: *size = DkVtxAttribSize_4x16, *type = DkVtxAttribType_Sint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT2: *size = DkVtxAttribSize_2x16, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT4: *size = DkVtxAttribSize_4x16, *type = DkVtxAttribType_Uint; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT2_NORM: *size = DkVtxAttribSize_2x16, *type = DkVtxAttribType_Snorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_SHORT4_NORM: *size = DkVtxAttribSize_4x16, *type = DkVtxAttribType_Snorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT2_NORM: *size = DkVtxAttribSize_2x16, *type = DkVtxAttribType_Unorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_USHORT4_NORM: *size = DkVtxAttribSize_4x16, *type = DkVtxAttribType_Unorm; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF2: *size = DkVtxAttribSize_2x16, *type = DkVtxAttribType_Float; return true;
    case SDL_GPU_VERTEXELEMENTFORMAT_HALF4: *size = DkVtxAttribSize_4x16, *type = DkVtxAttribType_Float; return true;
    default: return false;
    }
}

static Uint32 DEKO_MipSize(Uint32 size, Uint32 level)
{
    size >>= level;
    return size ? size : 1;
}

// One level of one layer, as a 2D image: what a render target, a copy and a blit take.
static void DEKO_LevelView(DkImageView *view, const DekoTexture *texture, Uint32 level, Uint32 layer)
{
    dkImageViewDefaults(view, &texture->image);
    view->mipLevelOffset = (uint8_t)level;
    view->mipLevelCount = 1;
    if (texture->layered) {
        view->type = DkImageType_2D;
        view->layerOffset = (uint16_t)layer;
        view->layerCount = 1;
    }
}

// Device

static void DEKO_DestroyWindowData(DekoRenderer *renderer, DekoWindowData *data);

static void DEKO_DestroyCommandBuffer(DekoRenderer *renderer, DekoCommandBuffer *cb)
{
    if (cb->cmdbuf) {
        dkCmdBufDestroy(cb->cmdbuf);
    }
    for (Uint32 i = 0; i < cb->num_cmd_chunks; i += 1) {
        DEKO_PoolFree(&renderer->data_pool, &cb->cmd_chunks[i]);
    }
    for (Uint32 i = 0; i < cb->num_uniform_chunks; i += 1) {
        DEKO_PoolFree(&renderer->data_pool, &cb->uniform_chunks[i]);
    }
    DEKO_ReleaseFenceRef(cb->fence);
    SDL_free(cb->cmd_chunks);
    SDL_free(cb->uniform_chunks);
    SDL_free(cb);
}

static void DEKO_DestroyDevice(SDL_GPUDevice *device)
{
    DekoRenderer *renderer = (DekoRenderer *)device->driverData;
    if (renderer->queue) {
        dkQueueWaitIdle(renderer->queue);
    }
    if (renderer->window) {
        SDL_ClearProperty(SDL_GetWindowProperties(renderer->window->window), DEKO_WINDOW_PROPERTY);
        DEKO_DestroyWindowData(renderer, renderer->window);
    }
    DEKO_Collect(renderer);
    for (Uint32 i = 0; i < renderer->num_deferred; i += 1) {
        DEKO_FreeDeferred(renderer, &renderer->deferred[i]);
    }
    renderer->num_deferred = 0;
    for (Uint32 i = 0; i < renderer->num_in_flight; i += 1) {
        DEKO_DestroyCommandBuffer(renderer, renderer->in_flight[i]);
    }
    for (Uint32 i = 0; i < renderer->num_active; i += 1) {
        DEKO_DestroyCommandBuffer(renderer, renderer->active[i]);
    }
    for (Uint32 i = 0; i < renderer->num_free_command_buffers; i += 1) {
        DEKO_DestroyCommandBuffer(renderer, renderer->free_command_buffers[i]);
    }
    if (renderer->queue) {
        dkQueueDestroy(renderer->queue);
    }
    DEKO_PoolDestroy(&renderer->image_pool);
    DEKO_PoolDestroy(&renderer->data_pool);
    DEKO_PoolDestroy(&renderer->code_pool);
    if (renderer->device) {
        dkDeviceDestroy(renderer->device);
    }
    if (renderer->props) {
        SDL_DestroyProperties(renderer->props);
    }
    if (renderer->lock) {
        SDL_DestroyMutex(renderer->lock);
    }
    SDL_free(renderer->free_images);
    SDL_free(renderer->free_samplers);
    SDL_free(renderer->free_command_buffers);
    SDL_free(renderer->in_flight);
    SDL_free(renderer->active);
    SDL_free(renderer->deferred);
    SDL_free(renderer);
    SDL_free(device);
}

static SDL_PropertiesID DEKO_GetDeviceProperties(SDL_GPUDevice *device)
{
    return ((DekoRenderer *)device->driverData)->props;
}

// Shaders and pipelines

static SDL_GPUShader *DEKO_CreateShader(SDL_GPURenderer *driverData, const SDL_GPUShaderCreateInfo *createinfo)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    if (createinfo->format != SDL_GPU_SHADERFORMAT_PRIVATE || createinfo->code_size < 4 ||
        SDL_memcmp(createinfo->code, "DKSH", 4) != 0) {
        SDL_SetError("deko3d: a shader must be a DKSH module (SDL_GPU_SHADERFORMAT_PRIVATE)");
        return NULL;
    }
    DekoShader *shader = (DekoShader *)SDL_calloc(1, sizeof(DekoShader));
    if (!shader) {
        return NULL;
    }
    SDL_LockMutex(renderer->lock);
    const bool allocated = DEKO_PoolAlloc(renderer, &renderer->code_pool,
                                          DEKO_ALIGN((Uint32)createinfo->code_size, DK_SHADER_CODE_ALIGNMENT),
                                          DK_SHADER_CODE_ALIGNMENT, &shader->code);
    SDL_UnlockMutex(renderer->lock);
    if (!allocated) {
        SDL_free(shader);
        return NULL;
    }
    SDL_memcpy(DEKO_CpuAddr(&shader->code), createinfo->code, createinfo->code_size);
    DkShaderMaker maker;
    dkShaderMakerDefaults(&maker, shader->code.block->mem, shader->code.offset);
    dkShaderInitialize(&shader->shader, &maker);
    const DkStage want = createinfo->stage == SDL_GPU_SHADERSTAGE_VERTEX ? DkStage_Vertex : DkStage_Fragment;
    if (!dkShaderIsValid(&shader->shader) || dkShaderGetStage(&shader->shader) != want) {
        SDL_LockMutex(renderer->lock);
        DEKO_PoolFree(&renderer->code_pool, &shader->code);
        SDL_UnlockMutex(renderer->lock);
        SDL_free(shader);
        SDL_SetError("deko3d: not a valid DKSH module for this stage");
        return NULL;
    }
    shader->stage = createinfo->stage;
    shader->num_samplers = createinfo->num_samplers;
    shader->num_uniform_buffers = createinfo->num_uniform_buffers;
    SDL_SetAtomicInt(&shader->refs, 1);
    return (SDL_GPUShader *)shader;
}

static void DEKO_ReleaseShaderRef(DekoRenderer *renderer, DekoShader *shader)
{
    if (shader && SDL_AtomicDecRef(&shader->refs)) {
        SDL_LockMutex(renderer->lock);
        DEKO_Defer(renderer, DEKO_DEFERRED_CODE, &shader->code, 0);
        SDL_UnlockMutex(renderer->lock);
        SDL_free(shader);
    }
}

static void DEKO_ReleaseShader(SDL_GPURenderer *driverData, SDL_GPUShader *shader)
{
    DEKO_ReleaseShaderRef((DekoRenderer *)driverData, (DekoShader *)shader);
}

static SDL_GPUGraphicsPipeline *DEKO_CreateGraphicsPipeline(SDL_GPURenderer *driverData,
                                                            const SDL_GPUGraphicsPipelineCreateInfo *info)
{
    (void)driverData;
    DekoPipeline *pipeline = (DekoPipeline *)SDL_calloc(1, sizeof(DekoPipeline));
    if (!pipeline) {
        return NULL;
    }
    pipeline->vertex = (DekoShader *)info->vertex_shader;
    pipeline->fragment = (DekoShader *)info->fragment_shader;
    SDL_AtomicIncRef(&pipeline->vertex->refs);
    SDL_AtomicIncRef(&pipeline->fragment->refs);
    pipeline->header.num_vertex_samplers = pipeline->vertex->num_samplers;
    pipeline->header.num_vertex_uniform_buffers = pipeline->vertex->num_uniform_buffers;
    pipeline->header.num_fragment_samplers = pipeline->fragment->num_samplers;
    pipeline->header.num_fragment_uniform_buffers = pipeline->fragment->num_uniform_buffers;

    switch (info->primitive_type) {
    case SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP: pipeline->primitive = DkPrimitive_TriangleStrip; break;
    case SDL_GPU_PRIMITIVETYPE_LINELIST: pipeline->primitive = DkPrimitive_Lines; break;
    case SDL_GPU_PRIMITIVETYPE_LINESTRIP: pipeline->primitive = DkPrimitive_LineStrip; break;
    case SDL_GPU_PRIMITIVETYPE_POINTLIST: pipeline->primitive = DkPrimitive_Points; break;
    default: pipeline->primitive = DkPrimitive_Triangles; break;
    }

    const SDL_GPURasterizerState *rs = &info->rasterizer_state;
    dkRasterizerStateDefaults(&pipeline->rasterizer);
    pipeline->rasterizer.depthClampEnable = rs->enable_depth_clip ? 0 : 1;
    pipeline->rasterizer.polygonModeFront = pipeline->rasterizer.polygonModeBack =
        rs->fill_mode == SDL_GPU_FILLMODE_LINE ? DkPolygonMode_Line : DkPolygonMode_Fill;
    pipeline->rasterizer.cullMode = rs->cull_mode == SDL_GPU_CULLMODE_FRONT  ? DkFace_Front
                                    : rs->cull_mode == SDL_GPU_CULLMODE_BACK ? DkFace_Back
                                                                             : DkFace_None;
    pipeline->rasterizer.frontFace = rs->front_face == SDL_GPU_FRONTFACE_CLOCKWISE ? DkFrontFace_CW : DkFrontFace_CCW;
    pipeline->rasterizer.depthBiasEnableMask = rs->enable_depth_bias ? DkPolygonFlag_All : 0;
    pipeline->depth_bias_constant = rs->depth_bias_constant_factor;
    pipeline->depth_bias_clamp = rs->depth_bias_clamp;
    pipeline->depth_bias_slope = rs->depth_bias_slope_factor;

    dkMultisampleStateDefaults(&pipeline->multisample);
    pipeline->multisample.mode = pipeline->multisample.rasterizerMode = DEKO_MsMode(info->multisample_state.sample_count);
    pipeline->multisample.alphaToCoverageEnable = info->multisample_state.enable_alpha_to_coverage;
    /* The GPU takes 16 bits a word here: a wider mask is a method error on the
       console (emulators accept it), and the queue stops at the first draw. */
    pipeline->sample_mask = (info->multisample_state.enable_mask ? info->multisample_state.sample_mask : 0xFFFFu) & 0xFFFFu;

    dkColorStateDefaults(&pipeline->color);
    dkColorWriteStateDefaults(&pipeline->color_write);
    pipeline->num_targets = info->target_info.num_color_targets;
    for (Uint32 i = 0; i < pipeline->num_targets && i < MAX_COLOR_TARGET_BINDINGS; i += 1) {
        const SDL_GPUColorTargetBlendState *bs = &info->target_info.color_target_descriptions[i].blend_state;
        dkBlendStateDefaults(&pipeline->blend[i]);
        dkColorStateSetBlendEnable(&pipeline->color, i, bs->enable_blend);
        if (bs->enable_blend) {
            dkBlendStateSetOps(&pipeline->blend[i], DEKO_BlendOp(bs->color_blend_op), DEKO_BlendOp(bs->alpha_blend_op));
            dkBlendStateSetFactors(&pipeline->blend[i], DEKO_BlendFactor(bs->src_color_blendfactor),
                                   DEKO_BlendFactor(bs->dst_color_blendfactor),
                                   DEKO_BlendFactor(bs->src_alpha_blendfactor),
                                   DEKO_BlendFactor(bs->dst_alpha_blendfactor));
        }
        dkColorWriteStateSetMask(&pipeline->color_write, i, bs->enable_color_write_mask ? bs->color_write_mask : 0xF);
    }

    const SDL_GPUDepthStencilState *ds = &info->depth_stencil_state;
    dkDepthStencilStateDefaults(&pipeline->depth_stencil);
    pipeline->depth_stencil.depthTestEnable = ds->enable_depth_test;
    pipeline->depth_stencil.depthWriteEnable = ds->enable_depth_test && ds->enable_depth_write;
    pipeline->depth_stencil.depthCompareOp = DEKO_CompareOp(ds->compare_op);
    pipeline->depth_stencil.stencilTestEnable = ds->enable_stencil_test;
    if (ds->enable_stencil_test) {
        pipeline->depth_stencil.stencilFrontFailOp = DEKO_StencilOp(ds->front_stencil_state.fail_op);
        pipeline->depth_stencil.stencilFrontPassOp = DEKO_StencilOp(ds->front_stencil_state.pass_op);
        pipeline->depth_stencil.stencilFrontDepthFailOp = DEKO_StencilOp(ds->front_stencil_state.depth_fail_op);
        pipeline->depth_stencil.stencilFrontCompareOp = DEKO_CompareOp(ds->front_stencil_state.compare_op);
        pipeline->depth_stencil.stencilBackFailOp = DEKO_StencilOp(ds->back_stencil_state.fail_op);
        pipeline->depth_stencil.stencilBackPassOp = DEKO_StencilOp(ds->back_stencil_state.pass_op);
        pipeline->depth_stencil.stencilBackDepthFailOp = DEKO_StencilOp(ds->back_stencil_state.depth_fail_op);
        pipeline->depth_stencil.stencilBackCompareOp = DEKO_CompareOp(ds->back_stencil_state.compare_op);
    }
    pipeline->stencil_compare_mask = ds->compare_mask;
    pipeline->stencil_write_mask = ds->write_mask;

    // An attribute's location is its place in deko3d's list; the places between are fixed values.
    const SDL_GPUVertexInputState *vi = &info->vertex_input_state;
    for (Uint32 i = 0; i < MAX_VERTEX_ATTRIBUTES; i += 1) {
        pipeline->attribs[i].isFixed = 1;
        pipeline->attribs[i].size = DkVtxAttribSize_4x32;
        pipeline->attribs[i].type = DkVtxAttribType_Float;
    }
    for (Uint32 i = 0; i < vi->num_vertex_attributes; i += 1) {
        const SDL_GPUVertexAttribute *a = &vi->vertex_attributes[i];
        DkVtxAttribSize size;
        DkVtxAttribType type;
        if (a->location >= MAX_VERTEX_ATTRIBUTES || a->buffer_slot >= MAX_VERTEX_BUFFERS ||
            !DEKO_VertexFormat(a->format, &size, &type)) {
            SDL_SetError("deko3d: vertex attribute %u cannot be used", (unsigned)i);
            SDL_AtomicDecRef(&pipeline->vertex->refs);
            SDL_AtomicDecRef(&pipeline->fragment->refs);
            SDL_free(pipeline);
            return NULL;
        }
        DkVtxAttribState *state = &pipeline->attribs[a->location];
        state->isFixed = 0;
        state->bufferId = a->buffer_slot;
        state->offset = a->offset;
        state->size = size;
        state->type = type;
        if (a->location + 1 > pipeline->num_attribs) {
            pipeline->num_attribs = a->location + 1;
        }
    }
    for (Uint32 i = 0; i < vi->num_vertex_buffers; i += 1) {
        const SDL_GPUVertexBufferDescription *b = &vi->vertex_buffer_descriptions[i];
        if (b->slot >= MAX_VERTEX_BUFFERS) {
            continue;
        }
        pipeline->buffers[b->slot].stride = b->pitch;
        pipeline->buffers[b->slot].divisor = b->input_rate == SDL_GPU_VERTEXINPUTRATE_INSTANCE ? 1 : 0;
        if (b->slot + 1 > pipeline->num_buffers) {
            pipeline->num_buffers = b->slot + 1;
        }
    }
    return (SDL_GPUGraphicsPipeline *)pipeline;
}

static void DEKO_ReleaseGraphicsPipeline(SDL_GPURenderer *driverData, SDL_GPUGraphicsPipeline *graphicsPipeline)
{
    DekoPipeline *pipeline = (DekoPipeline *)graphicsPipeline;
    DEKO_ReleaseShaderRef((DekoRenderer *)driverData, pipeline->vertex);
    DEKO_ReleaseShaderRef((DekoRenderer *)driverData, pipeline->fragment);
    SDL_free(pipeline);
}

static SDL_GPUComputePipeline *DEKO_CreateComputePipeline(SDL_GPURenderer *driverData,
                                                          const SDL_GPUComputePipelineCreateInfo *createinfo)
{
    (void)driverData;
    (void)createinfo;
    SDL_SetError("deko3d: compute pipelines are not supported");
    return NULL;
}

static void DEKO_ReleaseComputePipeline(SDL_GPURenderer *driverData, SDL_GPUComputePipeline *computePipeline)
{
    (void)driverData;
    (void)computePipeline;
}

// Samplers

static SDL_GPUSampler *DEKO_CreateSampler(SDL_GPURenderer *driverData, const SDL_GPUSamplerCreateInfo *info)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    DekoSampler *sampler = (DekoSampler *)SDL_calloc(1, sizeof(DekoSampler));
    if (!sampler) {
        return NULL;
    }
    SDL_LockMutex(renderer->lock);
    if (renderer->num_free_samplers == 0) {
        DEKO_Collect(renderer);
    }
    if (renderer->num_free_samplers == 0) {
        SDL_UnlockMutex(renderer->lock);
        SDL_free(sampler);
        SDL_SetError("deko3d: too many samplers");
        return NULL;
    }
    sampler->descriptor = renderer->free_samplers[--renderer->num_free_samplers];

    DkSampler s;
    dkSamplerDefaults(&s);
    s.minFilter = info->min_filter == SDL_GPU_FILTER_LINEAR ? DkFilter_Linear : DkFilter_Nearest;
    s.magFilter = info->mag_filter == SDL_GPU_FILTER_LINEAR ? DkFilter_Linear : DkFilter_Nearest;
    s.mipFilter = info->mipmap_mode == SDL_GPU_SAMPLERMIPMAPMODE_LINEAR ? DkMipFilter_Linear : DkMipFilter_Nearest;
    s.wrapMode[0] = DEKO_WrapMode(info->address_mode_u);
    s.wrapMode[1] = DEKO_WrapMode(info->address_mode_v);
    s.wrapMode[2] = DEKO_WrapMode(info->address_mode_w);
    s.lodClampMin = info->min_lod;
    s.lodClampMax = info->max_lod;
    s.lodBias = info->mip_lod_bias;
    s.compareEnable = info->enable_compare;
    s.compareOp = DEKO_CompareOp(info->compare_op);
    s.maxAnisotropy = info->enable_anisotropy ? SDL_clamp(info->max_anisotropy, 1.0f, 16.0f) : 1.0f;
    DkSamplerDescriptor *table = (DkSamplerDescriptor *)DEKO_CpuAddr(&renderer->sampler_descriptors);
    dkSamplerDescriptorInitialize(&table[sampler->descriptor], &s);
    renderer->descriptor_generation += 1;
    SDL_UnlockMutex(renderer->lock);
    return (SDL_GPUSampler *)sampler;
}

static void DEKO_ReleaseSampler(SDL_GPURenderer *driverData, SDL_GPUSampler *sampler)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    SDL_LockMutex(renderer->lock);
    DEKO_Defer(renderer, DEKO_DEFERRED_SAMPLER_DESCRIPTOR, NULL, ((DekoSampler *)sampler)->descriptor);
    SDL_UnlockMutex(renderer->lock);
    SDL_free(sampler);
}

// Textures

static bool DEKO_FormatBlittable(SDL_GPUTextureFormat format)
{
    // The 2D engine's formats (deko3d's FormatTraitFlags_CanUse2DEngine), less the integer ones.
    return !IsCompressedFormat(format) && !IsIntegerFormat(format) && !IsDepthFormat(format) &&
           format != SDL_GPU_TEXTUREFORMAT_R11G11B10_UFLOAT && DEKO_ImageFormat(format) != DkImageFormat_None;
}

// (With the renderer's lock held.)
static DekoTexture *DEKO_CreateTextureInternal(DekoRenderer *renderer, const SDL_GPUTextureCreateInfo *info, bool swapchain)
{
    const DkImageFormat format = DEKO_ImageFormat(info->format);
    if (format == DkImageFormat_None) {
        SDL_SetError("deko3d: texture format %d is not supported", (int)info->format);
        return NULL;
    }
    DekoTexture *texture = (DekoTexture *)SDL_calloc(1, sizeof(DekoTexture));
    if (!texture) {
        return NULL;
    }
    texture->header.info = *info;
    texture->descriptor = -1;
    texture->is_depth = IsDepthFormat(info->format);

    DkImageLayoutMaker maker;
    dkImageLayoutMakerDefaults(&maker, renderer->device);
    maker.format = format;
    maker.dimensions[0] = info->width;
    maker.dimensions[1] = info->height;
    maker.dimensions[2] = info->layer_count_or_depth;
    maker.mipLevels = info->num_levels ? info->num_levels : 1;
    switch (info->type) {
    case SDL_GPU_TEXTURETYPE_2D_ARRAY:
        maker.type = DkImageType_2DArray;
        texture->layered = true;
        break;
    case SDL_GPU_TEXTURETYPE_3D:
        maker.type = DkImageType_3D;
        break;
    case SDL_GPU_TEXTURETYPE_CUBE:
        maker.type = DkImageType_Cubemap;
        texture->layered = true;
        break;
    case SDL_GPU_TEXTURETYPE_CUBE_ARRAY:
        maker.type = DkImageType_CubemapArray;
        maker.dimensions[2] = info->layer_count_or_depth / 6;
        texture->layered = true;
        break;
    default:
        if (info->sample_count != SDL_GPU_SAMPLECOUNT_1) {
            maker.type = DkImageType_2DMS;
            maker.msMode = DEKO_MsMode(info->sample_count);
        } else {
            maker.type = DkImageType_2D;
        }
        break;
    }
    texture->blittable = info->type != SDL_GPU_TEXTURETYPE_3D && DEKO_FormatBlittable(info->format);
    if (info->usage & (SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
        maker.flags |= DkImageFlags_UsageRender;
    }
    if (texture->blittable) {
        maker.flags |= DkImageFlags_Usage2DEngine;
    }
    if (swapchain) {
        maker.flags |= DkImageFlags_UsagePresent;
    }

    DkImageLayout layout;
    dkImageLayoutInitialize(&layout, &maker);
    const Uint64 size = dkImageLayoutGetSize(&layout);
    const Uint32 align = dkImageLayoutGetAlignment(&layout);
    if (size > 0x7FFFFFFFu ||
        !DEKO_PoolAlloc(renderer, &renderer->image_pool, DEKO_ALIGN((Uint32)size, DK_MEMBLOCK_ALIGNMENT),
                        SDL_max(align, DK_MEMBLOCK_ALIGNMENT), &texture->mem)) {
        SDL_free(texture);
        return NULL;
    }
    dkImageInitialize(&texture->image, &layout, texture->mem.block->mem, texture->mem.offset);

    if (info->usage & SDL_GPU_TEXTUREUSAGE_SAMPLER) {
        if (renderer->num_free_images == 0) {
            DEKO_Collect(renderer);
        }
        if (renderer->num_free_images == 0) {
            DEKO_PoolFree(&renderer->image_pool, &texture->mem);
            SDL_free(texture);
            SDL_SetError("deko3d: too many textures");
            return NULL;
        }
        texture->descriptor = renderer->free_images[--renderer->num_free_images];
        DkImageView view;
        dkImageViewDefaults(&view, &texture->image);
        DkImageDescriptor *table = (DkImageDescriptor *)DEKO_CpuAddr(&renderer->image_descriptors);
        dkImageDescriptorInitialize(&table[texture->descriptor], &view, false, false);
        renderer->descriptor_generation += 1;
    }
    return texture;
}

// (With the renderer's lock held.)
static void DEKO_ReleaseTextureInternal(DekoRenderer *renderer, DekoTexture *texture)
{
    DEKO_Defer(renderer, DEKO_DEFERRED_IMAGE, &texture->mem, 0);
    if (texture->descriptor >= 0) {
        DEKO_Defer(renderer, DEKO_DEFERRED_IMAGE_DESCRIPTOR, NULL, texture->descriptor);
    }
    SDL_free(texture);
}

static SDL_GPUTexture *DEKO_CreateTexture(SDL_GPURenderer *driverData, const SDL_GPUTextureCreateInfo *createinfo)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    SDL_LockMutex(renderer->lock);
    DekoTexture *texture = DEKO_CreateTextureInternal(renderer, createinfo, false);
    SDL_UnlockMutex(renderer->lock);
    return (SDL_GPUTexture *)texture;
}

static void DEKO_ReleaseTexture(SDL_GPURenderer *driverData, SDL_GPUTexture *texture)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    SDL_LockMutex(renderer->lock);
    DEKO_ReleaseTextureInternal(renderer, (DekoTexture *)texture);
    SDL_UnlockMutex(renderer->lock);
}

static bool DEKO_SupportsTextureFormat(SDL_GPURenderer *driverData, SDL_GPUTextureFormat format, SDL_GPUTextureType type,
                                       SDL_GPUTextureUsageFlags usage)
{
    (void)driverData;
    if (DEKO_ImageFormat(format) == DkImageFormat_None) {
        return false;
    }
    if (usage & (SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ |
                 SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE | SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE)) {
        return false;
    }
    const bool depth = IsDepthFormat(format);
    if ((usage & SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET) && (!depth || type == SDL_GPU_TEXTURETYPE_3D)) {
        return false;
    }
    if ((usage & SDL_GPU_TEXTUREUSAGE_COLOR_TARGET) &&
        (depth || IsCompressedFormat(format) || format == SDL_GPU_TEXTUREFORMAT_B5G5R5A1_UNORM ||
         format == SDL_GPU_TEXTUREFORMAT_B5G6R5_UNORM)) {
        return false;
    }
    return true;
}

static bool DEKO_SupportsSampleCount(SDL_GPURenderer *driverData, SDL_GPUTextureFormat format, SDL_GPUSampleCount sampleCount)
{
    (void)driverData;
    return DEKO_ImageFormat(format) != DkImageFormat_None && !IsCompressedFormat(format) &&
           sampleCount <= SDL_GPU_SAMPLECOUNT_8;
}

// Buffers

static DekoBuffer *DEKO_CreateBufferInternal(DekoRenderer *renderer, Uint32 size, Uint32 align)
{
    DekoBuffer *buffer = (DekoBuffer *)SDL_calloc(1, sizeof(DekoBuffer));
    if (!buffer) {
        return NULL;
    }
    buffer->size = size;
    SDL_LockMutex(renderer->lock);
    const bool allocated = DEKO_PoolAlloc(renderer, &renderer->data_pool, size, align, &buffer->mem);
    SDL_UnlockMutex(renderer->lock);
    if (!allocated) {
        SDL_free(buffer);
        return NULL;
    }
    return buffer;
}

// New memory for a buffer whose own the GPU may still read.
static bool DEKO_CycleBuffer(DekoRenderer *renderer, DekoBuffer *buffer, Uint32 align)
{
    DekoAlloc fresh;
    SDL_LockMutex(renderer->lock);
    const bool allocated = DEKO_PoolAlloc(renderer, &renderer->data_pool, buffer->size, align, &fresh);
    if (allocated) {
        DEKO_Defer(renderer, DEKO_DEFERRED_DATA, &buffer->mem, 0);
        buffer->mem = fresh;
        buffer->used = false;
    }
    SDL_UnlockMutex(renderer->lock);
    return allocated;
}

static SDL_GPUBuffer *DEKO_CreateBuffer(SDL_GPURenderer *driverData, SDL_GPUBufferUsageFlags usageFlags, Uint32 size,
                                        const char *debugName)
{
    (void)usageFlags;
    (void)debugName;
    return (SDL_GPUBuffer *)DEKO_CreateBufferInternal((DekoRenderer *)driverData, size, 64);
}

static SDL_GPUTransferBuffer *DEKO_CreateTransferBuffer(SDL_GPURenderer *driverData, SDL_GPUTransferBufferUsage usage,
                                                        Uint32 size, const char *debugName)
{
    (void)usage;
    (void)debugName;
    return (SDL_GPUTransferBuffer *)DEKO_CreateBufferInternal((DekoRenderer *)driverData, size, 64);
}

static void DEKO_ReleaseBuffer(SDL_GPURenderer *driverData, SDL_GPUBuffer *buffer)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    SDL_LockMutex(renderer->lock);
    DEKO_Defer(renderer, DEKO_DEFERRED_DATA, &((DekoBuffer *)buffer)->mem, 0);
    SDL_UnlockMutex(renderer->lock);
    SDL_free(buffer);
}

static void DEKO_ReleaseTransferBuffer(SDL_GPURenderer *driverData, SDL_GPUTransferBuffer *transferBuffer)
{
    DEKO_ReleaseBuffer(driverData, (SDL_GPUBuffer *)transferBuffer);
}

static void *DEKO_MapTransferBuffer(SDL_GPURenderer *driverData, SDL_GPUTransferBuffer *transferBuffer, bool cycle)
{
    DekoBuffer *buffer = (DekoBuffer *)transferBuffer;
    if (cycle && buffer->used && !DEKO_CycleBuffer((DekoRenderer *)driverData, buffer, 64)) {
        return NULL;
    }
    return DEKO_CpuAddr(&buffer->mem);
}

static void DEKO_UnmapTransferBuffer(SDL_GPURenderer *driverData, SDL_GPUTransferBuffer *transferBuffer)
{
    (void)driverData;
    (void)transferBuffer;
}

static void DEKO_SetBufferName(SDL_GPURenderer *driverData, SDL_GPUBuffer *buffer, const char *text)
{
    (void)driverData;
    (void)buffer;
    (void)text;
}

static void DEKO_SetTextureName(SDL_GPURenderer *driverData, SDL_GPUTexture *texture, const char *text)
{
    (void)driverData;
    (void)texture;
    (void)text;
}

static void DEKO_InsertDebugLabel(SDL_GPUCommandBuffer *commandBuffer, const char *text)
{
    (void)commandBuffer;
    (void)text;
}

static void DEKO_PushDebugGroup(SDL_GPUCommandBuffer *commandBuffer, const char *name)
{
    (void)commandBuffer;
    (void)name;
}

static void DEKO_PopDebugGroup(SDL_GPUCommandBuffer *commandBuffer)
{
    (void)commandBuffer;
}

// Command buffers

// deko3d asks for more command memory in the middle of a recording call.
static void DEKO_AddCommandMemory(void *userdata, DkCmdBuf cmdbuf, size_t min_size)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)userdata;
    DekoRenderer *renderer = cb->renderer;
    Uint32 size = DEKO_CMD_CHUNK_SIZE;
    if (min_size > size) {
        size = DEKO_ALIGN((Uint32)min_size, DK_MEMBLOCK_ALIGNMENT);
    }
    DekoAlloc chunk;
    SDL_LockMutex(renderer->lock);
    const bool allocated = DEKO_PoolAlloc(renderer, &renderer->data_pool, size, 64, &chunk);
    SDL_UnlockMutex(renderer->lock);
    if (!allocated) {
        SDL_LogError(SDL_LOG_CATEGORY_GPU, "deko3d: no command memory");
        return;
    }
    EXPAND_ARRAY_IF_NEEDED(cb->cmd_chunks, DekoAlloc, cb->num_cmd_chunks + 1, cb->cap_cmd_chunks, cb->cap_cmd_chunks * 2 + 4);
    cb->cmd_chunks[cb->num_cmd_chunks++] = chunk;
    dkCmdBufAddMemory(cmdbuf, chunk.block->mem, chunk.offset, chunk.size);
}

// (With the renderer's lock held: a command buffer the GPU has finished.)
static void DEKO_RecycleCommandBuffer(DekoRenderer *renderer, DekoCommandBuffer *cb)
{
    DEKO_ReleaseFenceRef(cb->fence);
    cb->fence = NULL;
    // deko3d starts again in the chunk it was given last: that one stays, the others go back.
    dkCmdBufClear(cb->cmdbuf);
    if (cb->num_cmd_chunks > 1) {
        for (Uint32 i = 0; i + 1 < cb->num_cmd_chunks; i += 1) {
            DEKO_PoolFree(&renderer->data_pool, &cb->cmd_chunks[i]);
        }
        cb->cmd_chunks[0] = cb->cmd_chunks[cb->num_cmd_chunks - 1];
        cb->num_cmd_chunks = 1;
    }
    EXPAND_ARRAY_IF_NEEDED(renderer->free_command_buffers, DekoCommandBuffer *, renderer->num_free_command_buffers + 1,
                           renderer->cap_free_command_buffers, renderer->cap_free_command_buffers * 2 + 8);
    renderer->free_command_buffers[renderer->num_free_command_buffers++] = cb;
}

static SDL_GPUCommandBuffer *DEKO_AcquireCommandBuffer(SDL_GPURenderer *driverData)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    DekoCommandBuffer *cb = NULL;
    SDL_LockMutex(renderer->lock);
    if (renderer->num_free_command_buffers == 0) {
        DEKO_Collect(renderer);
    }
    if (renderer->num_free_command_buffers > 0) {
        cb = renderer->free_command_buffers[--renderer->num_free_command_buffers];
    }
    if (!cb) {
        cb = (DekoCommandBuffer *)SDL_calloc(1, sizeof(DekoCommandBuffer));
        if (cb) {
            cb->renderer = renderer;
            DkCmdBufMaker maker;
            dkCmdBufMakerDefaults(&maker, renderer->device);
            maker.userData = cb;
            maker.cbAddMem = DEKO_AddCommandMemory;
            cb->cmdbuf = dkCmdBufCreate(&maker);
        }
        if (!cb || !cb->cmdbuf) {
            SDL_free(cb);
            SDL_UnlockMutex(renderer->lock);
            SDL_SetError("deko3d: no command buffer");
            return NULL;
        }
    }
    cb->acquire_id = ++renderer->acquire_counter;
    EXPAND_ARRAY_IF_NEEDED(renderer->active, DekoCommandBuffer *, renderer->num_active + 1, renderer->cap_active,
                           renderer->cap_active * 2 + 8);
    renderer->active[renderer->num_active++] = cb;
    SDL_UnlockMutex(renderer->lock);

    cb->pipeline = NULL;
    SDL_zeroa(cb->uniforms);
    cb->uniform_chunk = 0;
    cb->uniform_offset = 0;
    cb->stencil_reference = 0;
    cb->num_resolves = 0;
    cb->num_present_windows = 0;
    cb->downloads = false;
    cb->common.swapchain_texture_acquired = false;
    cb->common.submitted = false;

    // The descriptor tables: every texture and sampler is an index into them.
    dkCmdBufBindImageDescriptorSet(cb->cmdbuf, DEKO_GpuAddr(&renderer->image_descriptors), DEKO_MAX_IMAGES);
    dkCmdBufBindSamplerDescriptorSet(cb->cmdbuf, DEKO_GpuAddr(&renderer->sampler_descriptors), DEKO_MAX_SAMPLERS);
    dkCmdBufBarrier(cb->cmdbuf, DkBarrier_None, DkInvalidateFlags_Descriptors);
    cb->descriptor_generation = renderer->descriptor_generation;
    return (SDL_GPUCommandBuffer *)cb;
}

// A descriptor written since this command buffer last looked: the GPU's copy of the tables is stale.
static inline void DEKO_SyncDescriptors(DekoCommandBuffer *cb)
{
    const Uint32 generation = cb->renderer->descriptor_generation;
    if (cb->descriptor_generation != generation) {
        cb->descriptor_generation = generation;
        dkCmdBufBarrier(cb->cmdbuf, DkBarrier_None, DkInvalidateFlags_Descriptors);
    }
}

// Uniforms

static void DEKO_PushUniformData(DekoCommandBuffer *cb, Uint32 stage, Uint32 slot, const void *data, Uint32 length)
{
    DekoRenderer *renderer = cb->renderer;
    if (slot >= MAX_UNIFORM_BUFFERS_PER_STAGE || length == 0 || length > DK_UNIFORM_BUF_MAX_SIZE) {
        return;
    }
    const Uint32 size = DEKO_ALIGN(length, DK_UNIFORM_BUF_ALIGNMENT);
    if (cb->num_uniform_chunks == 0 || cb->uniform_offset + size > DEKO_UNIFORM_CHUNK_SIZE) {
        if (cb->num_uniform_chunks > 0 && cb->uniform_chunk + 1 < cb->num_uniform_chunks) {
            cb->uniform_chunk += 1;
        } else {
            DekoAlloc chunk;
            SDL_LockMutex(renderer->lock);
            const bool allocated = DEKO_PoolAlloc(renderer, &renderer->data_pool, DEKO_UNIFORM_CHUNK_SIZE,
                                                  DK_UNIFORM_BUF_ALIGNMENT, &chunk);
            SDL_UnlockMutex(renderer->lock);
            if (!allocated) {
                return;
            }
            EXPAND_ARRAY_IF_NEEDED(cb->uniform_chunks, DekoAlloc, cb->num_uniform_chunks + 1, cb->cap_uniform_chunks,
                                   cb->cap_uniform_chunks * 2 + 4);
            cb->uniform_chunks[cb->num_uniform_chunks++] = chunk;
            cb->uniform_chunk = cb->num_uniform_chunks - 1;
        }
        cb->uniform_offset = 0;
    }
    const DekoAlloc *chunk = &cb->uniform_chunks[cb->uniform_chunk];
    Uint8 *dst = DEKO_CpuAddr(chunk) + cb->uniform_offset;
    SDL_memcpy(dst, data, length);
    if (size > length) {
        SDL_memset(dst + length, 0, size - length);
    }
    cb->uniforms[stage][slot].addr = DEKO_GpuAddr(chunk) + cb->uniform_offset;
    cb->uniforms[stage][slot].size = size;
    cb->uniforms[stage][slot].dirty = true;
    cb->uniform_offset += size;
}

static void DEKO_PushVertexUniformData(SDL_GPUCommandBuffer *commandBuffer, Uint32 slotIndex, const void *data, Uint32 length)
{
    DEKO_PushUniformData((DekoCommandBuffer *)commandBuffer, 0, slotIndex, data, length);
}

static void DEKO_PushFragmentUniformData(SDL_GPUCommandBuffer *commandBuffer, Uint32 slotIndex, const void *data, Uint32 length)
{
    DEKO_PushUniformData((DekoCommandBuffer *)commandBuffer, 1, slotIndex, data, length);
}

static void DEKO_PushComputeUniformData(SDL_GPUCommandBuffer *commandBuffer, Uint32 slotIndex, const void *data, Uint32 length)
{
    (void)commandBuffer;
    (void)slotIndex;
    (void)data;
    (void)length;
}

static inline void DEKO_FlushUniforms(DekoCommandBuffer *cb)
{
    for (Uint32 stage = 0; stage < 2; stage += 1) {
        for (Uint32 slot = 0; slot < MAX_UNIFORM_BUFFERS_PER_STAGE; slot += 1) {
            DekoUniformSlot *u = &cb->uniforms[stage][slot];
            if (u->dirty) {
                u->dirty = false;
                dkCmdBufBindUniformBuffer(cb->cmdbuf, stage == 0 ? DkStage_Vertex : DkStage_Fragment, slot, u->addr, u->size);
            }
        }
    }
}

// Render passes

static void DEKO_SetFullViewport(DekoCommandBuffer *cb, Uint32 width, Uint32 height)
{
    const DkViewport viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    const DkScissor scissor = { 0, 0, width, height };
    dkCmdBufSetViewports(cb->cmdbuf, 0, &viewport, 1);
    dkCmdBufSetScissors(cb->cmdbuf, 0, &scissor, 1);
}

static void DEKO_BeginRenderPass(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUColorTargetInfo *colorTargetInfos,
                                 Uint32 numColorTargets, const SDL_GPUDepthStencilTargetInfo *depthStencilTargetInfo)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DkImageView color_views[MAX_COLOR_TARGET_BINDINGS];
    const DkImageView *color_view_list[MAX_COLOR_TARGET_BINDINGS];
    DkImageView depth_view;
    Uint32 width = SDL_MAX_UINT32, height = SDL_MAX_UINT32;

    cb->num_resolves = 0;
    for (Uint32 i = 0; i < numColorTargets; i += 1) {
        const SDL_GPUColorTargetInfo *info = &colorTargetInfos[i];
        DekoTexture *texture = (DekoTexture *)info->texture;
        const Uint32 layer = texture->header.info.type == SDL_GPU_TEXTURETYPE_3D ? 0 : info->layer_or_depth_plane;
        DEKO_LevelView(&color_views[i], texture, info->mip_level, layer);
        color_view_list[i] = &color_views[i];
        width = SDL_min(width, DEKO_MipSize(texture->header.info.width, info->mip_level));
        height = SDL_min(height, DEKO_MipSize(texture->header.info.height, info->mip_level));
        if ((info->store_op == SDL_GPU_STOREOP_RESOLVE || info->store_op == SDL_GPU_STOREOP_RESOLVE_AND_STORE) &&
            info->resolve_texture) {
            DekoResolve *resolve = &cb->resolves[cb->num_resolves++];
            resolve->source = texture;
            resolve->source_mip = info->mip_level;
            resolve->source_layer = layer;
            resolve->target = (DekoTexture *)info->resolve_texture;
            resolve->target_mip = info->resolve_mip_level;
            resolve->target_layer = info->resolve_layer;
        }
    }
    if (depthStencilTargetInfo) {
        DekoTexture *texture = (DekoTexture *)depthStencilTargetInfo->texture;
        DEKO_LevelView(&depth_view, texture, 0, 0);
        width = SDL_min(width, texture->header.info.width);
        height = SDL_min(height, texture->header.info.height);
    }
    dkCmdBufBindRenderTargets(cb->cmdbuf, color_view_list, numColorTargets, depthStencilTargetInfo ? &depth_view : NULL);
    DEKO_SetFullViewport(cb, width, height);

    for (Uint32 i = 0; i < numColorTargets; i += 1) {
        if (colorTargetInfos[i].load_op == SDL_GPU_LOADOP_CLEAR) {
            const SDL_FColor c = colorTargetInfos[i].clear_color;
            dkCmdBufClearColorFloat(cb->cmdbuf, i, DkColorMask_RGBA, c.r, c.g, c.b, c.a);
        }
    }
    if (depthStencilTargetInfo) {
        const bool clear_depth = depthStencilTargetInfo->load_op == SDL_GPU_LOADOP_CLEAR;
        const bool clear_stencil = depthStencilTargetInfo->stencil_load_op == SDL_GPU_LOADOP_CLEAR &&
                                   IsStencilFormat(((DekoTexture *)depthStencilTargetInfo->texture)->header.info.format);
        if (clear_depth || clear_stencil) {
            dkCmdBufClearDepthStencil(cb->cmdbuf, clear_depth, depthStencilTargetInfo->clear_depth,
                                      clear_stencil ? 0xFF : 0x00, depthStencilTargetInfo->clear_stencil);
        }
    }

    dkCmdBufSetBlendConst(cb->cmdbuf, 1.0f, 1.0f, 1.0f, 1.0f);
    cb->stencil_reference = 0;
    cb->pipeline = NULL; // (bound again: the pass before may have had another sample count)
}

static void DEKO_EndRenderPass(SDL_GPUCommandBuffer *commandBuffer)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    // What was drawn is in the targets before anything samples, copies or resolves them.
    dkCmdBufBarrier(cb->cmdbuf, DkBarrier_Fragments, DkInvalidateFlags_Image);
    for (Uint32 i = 0; i < cb->num_resolves; i += 1) {
        const DekoResolve *resolve = &cb->resolves[i];
        if (!resolve->source->blittable || !resolve->target->blittable) {
            DEKO_UNSUPPORTED("a multisample resolve of this texture format");
            continue;
        }
        DkImageView source, target;
        DEKO_LevelView(&source, resolve->source, resolve->source_mip, resolve->source_layer);
        DEKO_LevelView(&target, resolve->target, resolve->target_mip, resolve->target_layer);
        dkCmdBufResolveImage(cb->cmdbuf, &source, &target);
    }
    if (cb->num_resolves) {
        dkCmdBufBarrier(cb->cmdbuf, DkBarrier_None, DkInvalidateFlags_Image);
        cb->num_resolves = 0;
    }
}

static void DEKO_EmitStencil(DekoCommandBuffer *cb)
{
    const DekoPipeline *pipeline = cb->pipeline;
    if (pipeline && pipeline->depth_stencil.stencilTestEnable) {
        dkCmdBufSetStencil(cb->cmdbuf, DkFace_FrontAndBack, pipeline->stencil_write_mask, cb->stencil_reference,
                           pipeline->stencil_compare_mask);
    }
}

static void DEKO_BindGraphicsPipeline(SDL_GPUCommandBuffer *commandBuffer, SDL_GPUGraphicsPipeline *graphicsPipeline)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoPipeline *pipeline = (DekoPipeline *)graphicsPipeline;
    if (cb->pipeline == pipeline) {
        return;
    }
    cb->pipeline = pipeline;
    const DkShader *shaders[2] = { &pipeline->vertex->shader, &pipeline->fragment->shader };
    dkCmdBufBindShaders(cb->cmdbuf, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindRasterizerState(cb->cmdbuf, &pipeline->rasterizer);
    dkCmdBufBindMultisampleState(cb->cmdbuf, &pipeline->multisample);
    dkCmdBufSetSampleMask(cb->cmdbuf, pipeline->sample_mask);
    dkCmdBufBindColorState(cb->cmdbuf, &pipeline->color);
    dkCmdBufBindColorWriteState(cb->cmdbuf, &pipeline->color_write);
    if (pipeline->num_targets) {
        dkCmdBufBindBlendStates(cb->cmdbuf, 0, pipeline->blend, pipeline->num_targets);
    }
    dkCmdBufBindDepthStencilState(cb->cmdbuf, &pipeline->depth_stencil);
    if (pipeline->rasterizer.depthBiasEnableMask) {
        dkCmdBufSetDepthBias(cb->cmdbuf, pipeline->depth_bias_constant, pipeline->depth_bias_clamp, pipeline->depth_bias_slope);
    }
    dkCmdBufBindVtxAttribState(cb->cmdbuf, pipeline->attribs, pipeline->num_attribs);
    dkCmdBufBindVtxBufferState(cb->cmdbuf, pipeline->buffers, pipeline->num_buffers);
    DEKO_EmitStencil(cb);
    // The uniform buffers pushed so far are this pipeline's too.
    for (Uint32 stage = 0; stage < 2; stage += 1) {
        for (Uint32 slot = 0; slot < MAX_UNIFORM_BUFFERS_PER_STAGE; slot += 1) {
            if (cb->uniforms[stage][slot].size) {
                cb->uniforms[stage][slot].dirty = true;
            }
        }
    }
}

static void DEKO_SetViewport(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUViewport *viewport)
{
    const DkViewport v = { viewport->x, viewport->y, viewport->w, viewport->h, viewport->min_depth, viewport->max_depth };
    dkCmdBufSetViewports(((DekoCommandBuffer *)commandBuffer)->cmdbuf, 0, &v, 1);
}

static void DEKO_SetScissor(SDL_GPUCommandBuffer *commandBuffer, const SDL_Rect *scissor)
{
    const DkScissor s = { (uint32_t)SDL_max(scissor->x, 0), (uint32_t)SDL_max(scissor->y, 0),
                          (uint32_t)SDL_max(scissor->w, 0), (uint32_t)SDL_max(scissor->h, 0) };
    dkCmdBufSetScissors(((DekoCommandBuffer *)commandBuffer)->cmdbuf, 0, &s, 1);
}

static void DEKO_SetBlendConstants(SDL_GPUCommandBuffer *commandBuffer, SDL_FColor blendConstants)
{
    dkCmdBufSetBlendConst(((DekoCommandBuffer *)commandBuffer)->cmdbuf, blendConstants.r, blendConstants.g,
                          blendConstants.b, blendConstants.a);
}

static void DEKO_SetStencilReference(SDL_GPUCommandBuffer *commandBuffer, Uint8 reference)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    cb->stencil_reference = reference;
    DEKO_EmitStencil(cb);
}

static void DEKO_BindVertexBuffers(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot, const SDL_GPUBufferBinding *bindings,
                                   Uint32 numBindings)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    for (Uint32 i = 0; i < numBindings; i += 1) {
        DekoBuffer *buffer = (DekoBuffer *)bindings[i].buffer;
        buffer->used = true;
        dkCmdBufBindVtxBuffer(cb->cmdbuf, firstSlot + i, DEKO_GpuAddr(&buffer->mem) + bindings[i].offset,
                              buffer->size - bindings[i].offset);
    }
}

static void DEKO_BindIndexBuffer(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUBufferBinding *binding,
                                 SDL_GPUIndexElementSize indexElementSize)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoBuffer *buffer = (DekoBuffer *)binding->buffer;
    buffer->used = true;
    dkCmdBufBindIdxBuffer(cb->cmdbuf, indexElementSize == SDL_GPU_INDEXELEMENTSIZE_16BIT ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32,
                          DEKO_GpuAddr(&buffer->mem) + binding->offset);
}

static void DEKO_BindSamplers(DekoCommandBuffer *cb, DkStage stage, Uint32 firstSlot,
                              const SDL_GPUTextureSamplerBinding *bindings, Uint32 numBindings)
{
    DkResHandle handles[MAX_TEXTURE_SAMPLERS_PER_STAGE];
    if (firstSlot + numBindings > MAX_TEXTURE_SAMPLERS_PER_STAGE) {
        return;
    }
    DEKO_SyncDescriptors(cb);
    for (Uint32 i = 0; i < numBindings; i += 1) {
        const DekoTexture *texture = (const DekoTexture *)bindings[i].texture;
        const DekoSampler *sampler = (const DekoSampler *)bindings[i].sampler;
        handles[i] = dkMakeTextureHandle((uint32_t)SDL_max(texture->descriptor, 0), (uint32_t)sampler->descriptor);
    }
    dkCmdBufBindTextures(cb->cmdbuf, stage, firstSlot, handles, numBindings);
}

static void DEKO_BindVertexSamplers(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                    const SDL_GPUTextureSamplerBinding *textureSamplerBindings, Uint32 numBindings)
{
    DEKO_BindSamplers((DekoCommandBuffer *)commandBuffer, DkStage_Vertex, firstSlot, textureSamplerBindings, numBindings);
}

static void DEKO_BindFragmentSamplers(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                      const SDL_GPUTextureSamplerBinding *textureSamplerBindings, Uint32 numBindings)
{
    DEKO_BindSamplers((DekoCommandBuffer *)commandBuffer, DkStage_Fragment, firstSlot, textureSamplerBindings, numBindings);
}

static void DEKO_BindVertexStorageTextures(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                           SDL_GPUTexture *const *storageTextures, Uint32 numBindings)
{
    (void)commandBuffer;
    (void)firstSlot;
    (void)storageTextures;
    if (numBindings) {
        DEKO_UNSUPPORTED("a storage texture");
    }
}

static void DEKO_BindVertexStorageBuffers(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                          SDL_GPUBuffer *const *storageBuffers, Uint32 numBindings)
{
    (void)commandBuffer;
    (void)firstSlot;
    (void)storageBuffers;
    if (numBindings) {
        DEKO_UNSUPPORTED("a storage buffer");
    }
}

static void DEKO_BindFragmentStorageTextures(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                             SDL_GPUTexture *const *storageTextures, Uint32 numBindings)
{
    DEKO_BindVertexStorageTextures(commandBuffer, firstSlot, storageTextures, numBindings);
}

static void DEKO_BindFragmentStorageBuffers(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                            SDL_GPUBuffer *const *storageBuffers, Uint32 numBindings)
{
    DEKO_BindVertexStorageBuffers(commandBuffer, firstSlot, storageBuffers, numBindings);
}

static void DEKO_DrawIndexedPrimitives(SDL_GPUCommandBuffer *commandBuffer, Uint32 numIndices, Uint32 numInstances,
                                       Uint32 firstIndex, Sint32 vertexOffset, Uint32 firstInstance)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    if (!cb->pipeline) {
        return;
    }
    DEKO_FlushUniforms(cb);
    dkCmdBufDrawIndexed(cb->cmdbuf, cb->pipeline->primitive, numIndices, numInstances, firstIndex, vertexOffset, firstInstance);
}

static void DEKO_DrawPrimitives(SDL_GPUCommandBuffer *commandBuffer, Uint32 numVertices, Uint32 numInstances,
                                Uint32 firstVertex, Uint32 firstInstance)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    if (!cb->pipeline) {
        return;
    }
    DEKO_FlushUniforms(cb);
    dkCmdBufDraw(cb->cmdbuf, cb->pipeline->primitive, numVertices, numInstances, firstVertex, firstInstance);
}

static void DEKO_DrawPrimitivesIndirect(SDL_GPUCommandBuffer *commandBuffer, SDL_GPUBuffer *buffer, Uint32 offset, Uint32 drawCount)
{
    (void)commandBuffer;
    (void)buffer;
    (void)offset;
    (void)drawCount;
    DEKO_UNSUPPORTED("an indirect draw");
}

static void DEKO_DrawIndexedPrimitivesIndirect(SDL_GPUCommandBuffer *commandBuffer, SDL_GPUBuffer *buffer, Uint32 offset,
                                               Uint32 drawCount)
{
    DEKO_DrawPrimitivesIndirect(commandBuffer, buffer, offset, drawCount);
}

// Compute (not supported)

static void DEKO_BeginComputePass(SDL_GPUCommandBuffer *commandBuffer,
                                  const SDL_GPUStorageTextureReadWriteBinding *storageTextureBindings,
                                  Uint32 numStorageTextureBindings,
                                  const SDL_GPUStorageBufferReadWriteBinding *storageBufferBindings,
                                  Uint32 numStorageBufferBindings)
{
    (void)commandBuffer;
    (void)storageTextureBindings;
    (void)numStorageTextureBindings;
    (void)storageBufferBindings;
    (void)numStorageBufferBindings;
    DEKO_UNSUPPORTED("a compute pass");
}

static void DEKO_BindComputePipeline(SDL_GPUCommandBuffer *commandBuffer, SDL_GPUComputePipeline *computePipeline)
{
    (void)commandBuffer;
    (void)computePipeline;
}

static void DEKO_BindComputeSamplers(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                     const SDL_GPUTextureSamplerBinding *textureSamplerBindings, Uint32 numBindings)
{
    (void)commandBuffer;
    (void)firstSlot;
    (void)textureSamplerBindings;
    (void)numBindings;
}

static void DEKO_BindComputeStorageTextures(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                            SDL_GPUTexture *const *storageTextures, Uint32 numBindings)
{
    (void)commandBuffer;
    (void)firstSlot;
    (void)storageTextures;
    (void)numBindings;
}

static void DEKO_BindComputeStorageBuffers(SDL_GPUCommandBuffer *commandBuffer, Uint32 firstSlot,
                                           SDL_GPUBuffer *const *storageBuffers, Uint32 numBindings)
{
    (void)commandBuffer;
    (void)firstSlot;
    (void)storageBuffers;
    (void)numBindings;
}

static void DEKO_DispatchCompute(SDL_GPUCommandBuffer *commandBuffer, Uint32 groupcountX, Uint32 groupcountY, Uint32 groupcountZ)
{
    (void)commandBuffer;
    (void)groupcountX;
    (void)groupcountY;
    (void)groupcountZ;
}

static void DEKO_DispatchComputeIndirect(SDL_GPUCommandBuffer *commandBuffer, SDL_GPUBuffer *buffer, Uint32 offset)
{
    (void)commandBuffer;
    (void)buffer;
    (void)offset;
}

static void DEKO_EndComputePass(SDL_GPUCommandBuffer *commandBuffer)
{
    (void)commandBuffer;
}

// Copy passes

static void DEKO_BeginCopyPass(SDL_GPUCommandBuffer *commandBuffer)
{
    (void)commandBuffer;
}

static void DEKO_EndCopyPass(SDL_GPUCommandBuffer *commandBuffer)
{
    (void)commandBuffer;
}

// What a transfer buffer's rows and layers are, in bytes, for deko3d's copies.
static void DEKO_CopyBuf(DkCopyBuf *buf, const DekoBuffer *buffer, Uint32 offset, Uint32 pixels_per_row, Uint32 rows_per_layer,
                         SDL_GPUTextureFormat format, Uint32 w, Uint32 h)
{
    const Uint32 row_pixels = pixels_per_row ? pixels_per_row : w;
    const Uint32 rows = rows_per_layer ? rows_per_layer : h;
    const Uint32 block_h = (Uint32)Texture_GetBlockHeight(format);
    buf->addr = DEKO_GpuAddr(&buffer->mem) + offset;
    buf->rowLength = BytesPerRow((Sint32)row_pixels, format);
    buf->imageHeight = buf->rowLength * ((rows + block_h - 1) / block_h);
}

static void DEKO_UploadToTexture(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUTextureTransferInfo *source,
                                 const SDL_GPUTextureRegion *destination, bool cycle)
{
    (void)cycle;
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoBuffer *buffer = (DekoBuffer *)source->transfer_buffer;
    DekoTexture *texture = (DekoTexture *)destination->texture;
    const bool volume = texture->header.info.type == SDL_GPU_TEXTURETYPE_3D;
    buffer->used = true;

    DkCopyBuf src;
    DEKO_CopyBuf(&src, buffer, source->offset, source->pixels_per_row, source->rows_per_layer, texture->header.info.format,
                 destination->w, destination->h);
    DkImageView view;
    DEKO_LevelView(&view, texture, destination->mip_level, volume ? 0 : destination->layer);
    const DkImageRect rect = { destination->x, destination->y, volume ? destination->z : 0,
                               destination->w, destination->h, volume ? SDL_max(destination->d, 1u) : 1 };
    dkCmdBufCopyBufferToImage(cb->cmdbuf, &src, &view, &rect, 0);
    dkCmdBufBarrier(cb->cmdbuf, DkBarrier_None, DkInvalidateFlags_Image);
}

static void DEKO_UploadToBuffer(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUTransferBufferLocation *source,
                                const SDL_GPUBufferRegion *destination, bool cycle)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoBuffer *src = (DekoBuffer *)source->transfer_buffer;
    DekoBuffer *dst = (DekoBuffer *)destination->buffer;
    if (destination->size == 0) {
        return;
    }
    if (dst->used && cycle) {
        DEKO_CycleBuffer(cb->renderer, dst, 64);
    }
    // The GPU copies it, in its turn. (Not the CPU, even into memory nothing names yet: a
    // transfer buffer is memory the CPU does not cache, quick to write and slow to read.)
    src->used = true;
    dst->used = true;
    dkCmdBufCopyBuffer(cb->cmdbuf, DEKO_GpuAddr(&src->mem) + source->offset, DEKO_GpuAddr(&dst->mem) + destination->offset,
                       destination->size);
}

static void DEKO_CopyTextureToTexture(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUTextureLocation *source,
                                      const SDL_GPUTextureLocation *destination, Uint32 w, Uint32 h, Uint32 d, bool cycle)
{
    (void)cycle;
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoTexture *src = (DekoTexture *)source->texture;
    DekoTexture *dst = (DekoTexture *)destination->texture;
    const bool src_volume = src->header.info.type == SDL_GPU_TEXTURETYPE_3D;
    const bool dst_volume = dst->header.info.type == SDL_GPU_TEXTURETYPE_3D;
    DkImageView src_view, dst_view;
    DEKO_LevelView(&src_view, src, source->mip_level, src_volume ? 0 : source->layer);
    DEKO_LevelView(&dst_view, dst, destination->mip_level, dst_volume ? 0 : destination->layer);
    const DkImageRect src_rect = { source->x, source->y, src_volume ? source->z : 0, w, h, src_volume ? SDL_max(d, 1u) : 1 };
    const DkImageRect dst_rect = { destination->x, destination->y, dst_volume ? destination->z : 0, w, h,
                                   dst_volume ? SDL_max(d, 1u) : 1 };
    dkCmdBufCopyImage(cb->cmdbuf, &src_view, &src_rect, &dst_view, &dst_rect, 0);
    dkCmdBufBarrier(cb->cmdbuf, DkBarrier_None, DkInvalidateFlags_Image);
}

static void DEKO_CopyBufferToBuffer(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUBufferLocation *source,
                                    const SDL_GPUBufferLocation *destination, Uint32 size, bool cycle)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoBuffer *src = (DekoBuffer *)source->buffer;
    DekoBuffer *dst = (DekoBuffer *)destination->buffer;
    if (dst->used && cycle && dst != src) {
        DEKO_CycleBuffer(cb->renderer, dst, 64);
    }
    src->used = true;
    dst->used = true;
    dkCmdBufCopyBuffer(cb->cmdbuf, DEKO_GpuAddr(&src->mem) + source->offset, DEKO_GpuAddr(&dst->mem) + destination->offset, size);
}

static void DEKO_DownloadFromTexture(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUTextureRegion *source,
                                     const SDL_GPUTextureTransferInfo *destination)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoTexture *texture = (DekoTexture *)source->texture;
    DekoBuffer *buffer = (DekoBuffer *)destination->transfer_buffer;
    const bool volume = texture->header.info.type == SDL_GPU_TEXTURETYPE_3D;
    buffer->used = true;
    cb->downloads = true;

    DkCopyBuf dst;
    DEKO_CopyBuf(&dst, buffer, destination->offset, destination->pixels_per_row, destination->rows_per_layer,
                 texture->header.info.format, source->w, source->h);
    DkImageView view;
    DEKO_LevelView(&view, texture, source->mip_level, volume ? 0 : source->layer);
    const DkImageRect rect = { source->x, source->y, volume ? source->z : 0, source->w, source->h,
                               volume ? SDL_max(source->d, 1u) : 1 };
    dkCmdBufCopyImageToBuffer(cb->cmdbuf, &view, &rect, &dst, 0);
}

static void DEKO_DownloadFromBuffer(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUBufferRegion *source,
                                    const SDL_GPUTransferBufferLocation *destination)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoBuffer *src = (DekoBuffer *)source->buffer;
    DekoBuffer *dst = (DekoBuffer *)destination->transfer_buffer;
    src->used = true;
    dst->used = true;
    cb->downloads = true;
    dkCmdBufCopyBuffer(cb->cmdbuf, DEKO_GpuAddr(&src->mem) + source->offset, DEKO_GpuAddr(&dst->mem) + destination->offset,
                       source->size);
}

// Blits and mipmaps: the 2D engine

static void DEKO_Blit(SDL_GPUCommandBuffer *commandBuffer, const SDL_GPUBlitInfo *info)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoTexture *src = (DekoTexture *)info->source.texture;
    DekoTexture *dst = (DekoTexture *)info->destination.texture;
    if (!src->blittable || !dst->blittable) {
        DEKO_UNSUPPORTED("a blit of this texture format");
        return;
    }
    DkImageView src_view, dst_view;
    DEKO_LevelView(&src_view, src, info->source.mip_level, info->source.layer_or_depth_plane);
    DEKO_LevelView(&dst_view, dst, info->destination.mip_level, info->destination.layer_or_depth_plane);

    if (info->load_op == SDL_GPU_LOADOP_CLEAR && (dst->header.info.usage & SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
        const DkImageView *target = &dst_view;
        dkCmdBufBindRenderTargets(cb->cmdbuf, &target, 1, NULL);
        DEKO_SetFullViewport(cb, DEKO_MipSize(dst->header.info.width, info->destination.mip_level),
                             DEKO_MipSize(dst->header.info.height, info->destination.mip_level));
        dkCmdBufClearColorFloat(cb->cmdbuf, 0, DkColorMask_RGBA, info->clear_color.r, info->clear_color.g, info->clear_color.b,
                                info->clear_color.a);
        dkCmdBufBarrier(cb->cmdbuf, DkBarrier_Fragments, DkInvalidateFlags_Image);
    }

    const DkImageRect src_rect = { info->source.x, info->source.y, 0, info->source.w, info->source.h, 1 };
    const DkImageRect dst_rect = { info->destination.x, info->destination.y, 0, info->destination.w, info->destination.h, 1 };
    if (!src_rect.width || !src_rect.height || !dst_rect.width || !dst_rect.height) {
        return;
    }
    uint32_t flags = info->filter == SDL_GPU_FILTER_LINEAR ? DkBlitFlag_FilterLinear : DkBlitFlag_FilterNearest;
    if (info->flip_mode & SDL_FLIP_HORIZONTAL) {
        flags |= DkBlitFlag_FlipX;
    }
    if (info->flip_mode & SDL_FLIP_VERTICAL) {
        flags |= DkBlitFlag_FlipY;
    }
    dkCmdBufBlitImage(cb->cmdbuf, &src_view, &src_rect, &dst_view, &dst_rect, flags, 0);
    dkCmdBufBarrier(cb->cmdbuf, DkBarrier_None, DkInvalidateFlags_Image);
}

static void DEKO_GenerateMipmaps(SDL_GPUCommandBuffer *commandBuffer, SDL_GPUTexture *texture)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoTexture *t = (DekoTexture *)texture;
    const SDL_GPUTextureCreateInfo *info = &t->header.info;
    if (info->num_levels <= 1) {
        return;
    }
    if (!t->blittable) {
        DEKO_UNSUPPORTED("mipmaps of this texture format");
        return;
    }
    const Uint32 layers = t->layered ? info->layer_count_or_depth : 1;
    for (Uint32 layer = 0; layer < layers; layer += 1) {
        for (Uint32 level = 1; level < info->num_levels; level += 1) {
            DkImageView src_view, dst_view;
            DEKO_LevelView(&src_view, t, level - 1, layer);
            DEKO_LevelView(&dst_view, t, level, layer);
            const DkImageRect src_rect = { 0, 0, 0, DEKO_MipSize(info->width, level - 1), DEKO_MipSize(info->height, level - 1), 1 };
            const DkImageRect dst_rect = { 0, 0, 0, DEKO_MipSize(info->width, level), DEKO_MipSize(info->height, level), 1 };
            dkCmdBufBlitImage(cb->cmdbuf, &src_view, &src_rect, &dst_view, &dst_rect, DkBlitFlag_FilterLinear, 0);
        }
    }
    dkCmdBufBarrier(cb->cmdbuf, DkBarrier_None, DkInvalidateFlags_Image);
}

// The window

static void DEKO_DestroySwapchain(DekoRenderer *renderer, DekoWindowData *data)
{
    if (data->swapchain) {
        dkSwapchainDestroy(data->swapchain);
        data->swapchain = NULL;
    }
    for (Uint32 i = 0; i < DEKO_SWAPCHAIN_IMAGES; i += 1) {
        if (data->textures[i]) {
            DEKO_ReleaseTextureInternal(renderer, data->textures[i]);
            data->textures[i] = NULL;
        }
    }
    data->acquired = -1;
}

// (With the renderer's lock held and the queue idle.)
static bool DEKO_CreateSwapchain(DekoRenderer *renderer, DekoWindowData *data)
{
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(data->window, &w, &h);
    if (w <= 0 || h <= 0) {
        w = 1280, h = 720;
    }
    SDL_GPUTextureCreateInfo info;
    SDL_zero(info);
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = data->composition == SDL_GPU_SWAPCHAINCOMPOSITION_SDR_LINEAR ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
                                                                               : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    info.width = (Uint32)w;
    info.height = (Uint32)h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.sample_count = SDL_GPU_SAMPLECOUNT_1;

    const DkImage *images[DEKO_SWAPCHAIN_IMAGES];
    for (Uint32 i = 0; i < DEKO_SWAPCHAIN_IMAGES; i += 1) {
        data->textures[i] = DEKO_CreateTextureInternal(renderer, &info, true);
        if (!data->textures[i]) {
            DEKO_DestroySwapchain(renderer, data);
            return false;
        }
        images[i] = &data->textures[i]->image;
    }
    DkSwapchainMaker maker;
    dkSwapchainMakerDefaults(&maker, renderer->device, nwindowGetDefault(), images, DEKO_SWAPCHAIN_IMAGES);
    data->swapchain = dkSwapchainCreate(&maker);
    if (!data->swapchain) {
        DEKO_DestroySwapchain(renderer, data);
        SDL_SetError("deko3d: no swapchain for the window");
        return false;
    }
    dkSwapchainSetSwapInterval(data->swapchain, 1);
    data->width = (Uint32)w;
    data->height = (Uint32)h;
    data->recreate = false;
    data->acquired = -1;
    return true;
}

static void DEKO_DestroyWindowData(DekoRenderer *renderer, DekoWindowData *data)
{
    for (Uint32 i = 0; i < data->num_present_fences; i += 1) {
        DEKO_ReleaseFenceRef(data->present_fences[i]);
    }
    DEKO_DestroySwapchain(renderer, data);
    if (renderer->window == data) {
        renderer->window = NULL;
    }
    SDL_free(data);
}

static DekoWindowData *DEKO_WindowData(SDL_Window *window)
{
    return (DekoWindowData *)SDL_GetPointerProperty(SDL_GetWindowProperties(window), DEKO_WINDOW_PROPERTY, NULL);
}

static bool DEKO_SupportsSwapchainComposition(SDL_GPURenderer *driverData, SDL_Window *window,
                                              SDL_GPUSwapchainComposition swapchainComposition)
{
    (void)driverData;
    (void)window;
    return swapchainComposition == SDL_GPU_SWAPCHAINCOMPOSITION_SDR ||
           swapchainComposition == SDL_GPU_SWAPCHAINCOMPOSITION_SDR_LINEAR;
}

static bool DEKO_SupportsPresentMode(SDL_GPURenderer *driverData, SDL_Window *window, SDL_GPUPresentMode presentMode)
{
    (void)driverData;
    (void)window;
    // The console's compositor shows a picture at a refresh, never between two.
    return presentMode == SDL_GPU_PRESENTMODE_VSYNC;
}

static bool DEKO_ClaimWindow(SDL_GPURenderer *driverData, SDL_Window *window)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    if (renderer->window) {
        return SDL_SetError("deko3d: the device already has the window");
    }
    DekoWindowData *data = (DekoWindowData *)SDL_calloc(1, sizeof(DekoWindowData));
    if (!data) {
        return false;
    }
    data->window = window;
    data->composition = SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    data->present_mode = SDL_GPU_PRESENTMODE_VSYNC;
    data->acquired = -1;
    SDL_LockMutex(renderer->lock);
    const bool created = DEKO_CreateSwapchain(renderer, data);
    SDL_UnlockMutex(renderer->lock);
    if (!created) {
        SDL_free(data);
        return false;
    }
    renderer->window = data;
    SDL_SetPointerProperty(SDL_GetWindowProperties(window), DEKO_WINDOW_PROPERTY, data);
    return true;
}

static void DEKO_ReleaseWindow(SDL_GPURenderer *driverData, SDL_Window *window)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    DekoWindowData *data = DEKO_WindowData(window);
    if (!data) {
        return;
    }
    SDL_LockMutex(renderer->lock);
    dkQueueWaitIdle(renderer->queue);
    DEKO_Collect(renderer);
    SDL_ClearProperty(SDL_GetWindowProperties(window), DEKO_WINDOW_PROPERTY);
    DEKO_DestroyWindowData(renderer, data);
    SDL_UnlockMutex(renderer->lock);
}

static bool DEKO_SetSwapchainParameters(SDL_GPURenderer *driverData, SDL_Window *window,
                                        SDL_GPUSwapchainComposition swapchainComposition, SDL_GPUPresentMode presentMode)
{
    DekoWindowData *data = DEKO_WindowData(window);
    if (!data) {
        return SDL_SetError("deko3d: the window is not claimed");
    }
    if (!DEKO_SupportsSwapchainComposition(driverData, window, swapchainComposition) ||
        !DEKO_SupportsPresentMode(driverData, window, presentMode)) {
        return SDL_SetError("deko3d: swapchain parameters not supported");
    }
    if (data->composition != swapchainComposition) {
        data->composition = swapchainComposition;
        data->recreate = true;
    }
    data->present_mode = presentMode;
    return true;
}

static bool DEKO_SetAllowedFramesInFlight(SDL_GPURenderer *driverData, Uint32 allowedFramesInFlight)
{
    ((DekoRenderer *)driverData)->allowed_frames_in_flight = SDL_clamp(allowedFramesInFlight, 1, MAX_FRAMES_IN_FLIGHT);
    return true;
}

static SDL_GPUTextureFormat DEKO_GetSwapchainTextureFormat(SDL_GPURenderer *driverData, SDL_Window *window)
{
    (void)driverData;
    const DekoWindowData *data = DEKO_WindowData(window);
    return (data && data->composition == SDL_GPU_SWAPCHAINCOMPOSITION_SDR_LINEAR) ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB
                                                                                  : SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
}

static bool DEKO_WaitForSwapchain(SDL_GPURenderer *driverData, SDL_Window *window)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    DekoWindowData *data = DEKO_WindowData(window);
    if (!data) {
        return SDL_SetError("deko3d: the window is not claimed");
    }
    // No more pictures on their way to the screen than allowed.
    while (data->num_present_fences >= renderer->allowed_frames_in_flight) {
        DekoFence *fence = data->present_fences[0];
        dkFenceWait(&fence->fence, -1);
        DEKO_ReleaseFenceRef(fence);
        data->num_present_fences -= 1;
        SDL_memmove(&data->present_fences[0], &data->present_fences[1], data->num_present_fences * sizeof(DekoFence *));
    }
    return true;
}

static bool DEKO_AcquireSwapchainTexture(SDL_GPUCommandBuffer *commandBuffer, SDL_Window *window, SDL_GPUTexture **swapchainTexture,
                                         Uint32 *swapchainTextureWidth, Uint32 *swapchainTextureHeight)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoRenderer *renderer = cb->renderer;
    DekoWindowData *data = DEKO_WindowData(window);
    *swapchainTexture = NULL;
    if (swapchainTextureWidth) {
        *swapchainTextureWidth = 0;
    }
    if (swapchainTextureHeight) {
        *swapchainTextureHeight = 0;
    }
    if (!data) {
        return SDL_SetError("deko3d: the window is not claimed");
    }
    if (data->acquired >= 0 || cb->num_present_windows >= MAX_PRESENT_COUNT) {
        return true; // (one picture of a window at a time)
    }
    DEKO_WaitForSwapchain((SDL_GPURenderer *)renderer, window);

    // The window's size changes when the console goes into or comes out of its dock.
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window, &w, &h);
    if (data->recreate || !data->swapchain || (w > 0 && h > 0 && ((Uint32)w != data->width || (Uint32)h != data->height))) {
        SDL_LockMutex(renderer->lock);
        dkQueueWaitIdle(renderer->queue);
        DEKO_DestroySwapchain(renderer, data);
        const bool created = DEKO_CreateSwapchain(renderer, data);
        SDL_UnlockMutex(renderer->lock);
        if (!created) {
            return false;
        }
    }

    int slot = -1;
    DkFence image_fence;
    dkSwapchainAcquireImage(data->swapchain, &slot, &image_fence);
    if (slot < 0 || slot >= DEKO_SWAPCHAIN_IMAGES) {
        return SDL_SetError("deko3d: no swapchain image");
    }
    SDL_LockMutex(renderer->lock);
    dkQueueWaitFence(renderer->queue, &image_fence);
    SDL_UnlockMutex(renderer->lock);

    data->acquired = slot;
    cb->present_windows[cb->num_present_windows++] = data;
    *swapchainTexture = (SDL_GPUTexture *)data->textures[slot];
    if (swapchainTextureWidth) {
        *swapchainTextureWidth = data->width;
    }
    if (swapchainTextureHeight) {
        *swapchainTextureHeight = data->height;
    }
    return true;
}

static bool DEKO_WaitAndAcquireSwapchainTexture(SDL_GPUCommandBuffer *commandBuffer, SDL_Window *window,
                                                SDL_GPUTexture **swapchainTexture, Uint32 *swapchainTextureWidth,
                                                Uint32 *swapchainTextureHeight)
{
    return DEKO_AcquireSwapchainTexture(commandBuffer, window, swapchainTexture, swapchainTextureWidth, swapchainTextureHeight);
}

// Submission and fences

// (With the renderer's lock held.)
static void DEKO_RemoveActive(DekoRenderer *renderer, DekoCommandBuffer *cb)
{
    for (Uint32 i = 0; i < renderer->num_active; i += 1) {
        if (renderer->active[i] == cb) {
            renderer->active[i] = renderer->active[--renderer->num_active];
            return;
        }
    }
}

static DekoFence *DEKO_SubmitInternal(DekoCommandBuffer *cb, bool keep_fence)
{
    DekoRenderer *renderer = cb->renderer;
    DekoFence *fence = (DekoFence *)SDL_calloc(1, sizeof(DekoFence));
    if (!fence) {
        return NULL;
    }
    SDL_SetAtomicInt(&fence->refs, keep_fence ? 2 : 1);

    SDL_LockMutex(renderer->lock);
    const DkCmdList list = dkCmdBufFinishList(cb->cmdbuf);
    dkQueueSubmitCommands(renderer->queue, list);
    dkQueueSignalFence(renderer->queue, &fence->fence, cb->downloads);
    for (Uint32 i = 0; i < cb->num_present_windows; i += 1) {
        DekoWindowData *data = cb->present_windows[i];
        if (data->acquired >= 0 && data->swapchain) {
            dkQueuePresentImage(renderer->queue, data->swapchain, data->acquired);
            renderer->presents += 1;
            data->acquired = -1;
            if (data->num_present_fences < MAX_FRAMES_IN_FLIGHT) {
                SDL_AtomicIncRef(&fence->refs);
                data->present_fences[data->num_present_fences++] = fence;
            }
        }
    }
    cb->num_present_windows = 0;
    dkQueueFlush(renderer->queue);

    cb->fence = fence;
    DEKO_RemoveActive(renderer, cb);
    EXPAND_ARRAY_IF_NEEDED(renderer->in_flight, DekoCommandBuffer *, renderer->num_in_flight + 1, renderer->cap_in_flight,
                           renderer->cap_in_flight * 2 + 8);
    renderer->in_flight[renderer->num_in_flight++] = cb;

    DEKO_Collect(renderer);
    // The CPU does not get further ahead of the GPU than this.
    while (renderer->num_in_flight > DEKO_MAX_IN_FLIGHT) {
        dkFenceWait(&renderer->in_flight[0]->fence->fence, -1);
        DEKO_Collect(renderer);
    }
    const bool failed = dkQueueIsInErrorState(renderer->queue);
    SDL_UnlockMutex(renderer->lock);
    if (failed) {
        SDL_SetError("deko3d: the GPU rejected the commands");
    }
    return fence;
}

static bool DEKO_Submit(SDL_GPUCommandBuffer *commandBuffer)
{
    return DEKO_SubmitInternal((DekoCommandBuffer *)commandBuffer, false) != NULL;
}

static SDL_GPUFence *DEKO_SubmitAndAcquireFence(SDL_GPUCommandBuffer *commandBuffer)
{
    return (SDL_GPUFence *)DEKO_SubmitInternal((DekoCommandBuffer *)commandBuffer, true);
}

static bool DEKO_Cancel(SDL_GPUCommandBuffer *commandBuffer)
{
    DekoCommandBuffer *cb = (DekoCommandBuffer *)commandBuffer;
    DekoRenderer *renderer = cb->renderer;
    SDL_LockMutex(renderer->lock);
    dkCmdBufFinishList(cb->cmdbuf); // (signed off, never submitted)
    DEKO_RemoveActive(renderer, cb);
    DEKO_RecycleCommandBuffer(renderer, cb);
    SDL_UnlockMutex(renderer->lock);
    return true;
}

static bool DEKO_Wait(SDL_GPURenderer *driverData)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    SDL_LockMutex(renderer->lock);
    dkQueueWaitIdle(renderer->queue);
    DEKO_Collect(renderer);
    SDL_UnlockMutex(renderer->lock);
    return true;
}

static bool DEKO_WaitForFences(SDL_GPURenderer *driverData, bool waitAll, SDL_GPUFence *const *fences, Uint32 numFences)
{
    DekoRenderer *renderer = (DekoRenderer *)driverData;
    if (waitAll) {
        for (Uint32 i = 0; i < numFences; i += 1) {
            dkFenceWait(&((DekoFence *)fences[i])->fence, -1);
        }
    } else if (numFences > 0) {
        bool done = false;
        while (!done) {
            for (Uint32 i = 0; i < numFences && !done; i += 1) {
                done = dkFenceWait(&((DekoFence *)fences[i])->fence, 1000000) == DkResult_Success;
            }
        }
    }
    SDL_LockMutex(renderer->lock);
    DEKO_Collect(renderer);
    SDL_UnlockMutex(renderer->lock);
    return true;
}

static bool DEKO_QueryFence(SDL_GPURenderer *driverData, SDL_GPUFence *fence)
{
    (void)driverData;
    return dkFenceWait(&((DekoFence *)fence)->fence, 0) == DkResult_Success;
}

static void DEKO_ReleaseFence(SDL_GPURenderer *driverData, SDL_GPUFence *fence)
{
    (void)driverData;
    DEKO_ReleaseFenceRef((DekoFence *)fence);
}

// The driver

static bool DEKO_PrepareDriver(SDL_VideoDevice *_this, SDL_PropertiesID props)
{
    (void)props;
    // Only the Switch's own video driver has the window deko3d presents to.
    return _this && _this->name && SDL_strcasecmp(_this->name, "Switch") == 0;
}

static bool DEKO_InitPool(DekoPool *pool, Uint32 flags, Uint32 block_size, Uint32 tail)
{
    SDL_zerop(pool);
    pool->flags = flags;
    pool->block_size = block_size;
    pool->tail = tail;
    return true;
}

static SDL_GPUDevice *DEKO_CreateDevice(bool debugMode, bool preferLowPower, SDL_PropertiesID props)
{
    (void)preferLowPower;
    (void)props;
    DekoRenderer *renderer = (DekoRenderer *)SDL_calloc(1, sizeof(DekoRenderer));
    SDL_GPUDevice *result = (SDL_GPUDevice *)SDL_calloc(1, sizeof(SDL_GPUDevice));
    if (!renderer || !result) {
        SDL_free(renderer);
        SDL_free(result);
        return NULL;
    }
    result->driverData = (SDL_GPURenderer *)renderer;
    renderer->debug = debugMode;
    renderer->allowed_frames_in_flight = 2;
    renderer->lock = SDL_CreateMutex();

    DkDeviceMaker device_maker;
    dkDeviceMakerDefaults(&device_maker);
    device_maker.cbDebug = DEKO_DebugCallback;
    renderer->device = dkDeviceCreate(&device_maker);
    if (!renderer->device) {
        SDL_SetError("deko3d: no device");
        DEKO_DestroyDevice(result);
        return NULL;
    }
    DkQueueMaker queue_maker;
    dkQueueMakerDefaults(&queue_maker, renderer->device);
    queue_maker.flags = DkQueueFlags_Graphics | DkQueueFlags_MediumPrio | DkQueueFlags_EnableZcull;
    queue_maker.commandMemorySize = 4 * DK_QUEUE_MIN_CMDMEM_SIZE;
    queue_maker.flushThreshold = DK_QUEUE_MIN_CMDMEM_SIZE;
    renderer->queue = dkQueueCreate(&queue_maker);
    if (!renderer->queue) {
        SDL_SetError("deko3d: no queue");
        DEKO_DestroyDevice(result);
        return NULL;
    }

    DEKO_InitPool(&renderer->image_pool, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image, DEKO_IMAGE_BLOCK_SIZE, 0);
    DEKO_InitPool(&renderer->data_pool, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached, DEKO_DATA_BLOCK_SIZE, 0);
    DEKO_InitPool(&renderer->code_pool, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code,
                  DEKO_CODE_BLOCK_SIZE, DK_MEMBLOCK_ALIGNMENT);

    renderer->free_images = (Sint32 *)SDL_malloc(DEKO_MAX_IMAGES * sizeof(Sint32));
    renderer->free_samplers = (Sint32 *)SDL_malloc(DEKO_MAX_SAMPLERS * sizeof(Sint32));
    if (!renderer->lock || !renderer->free_images || !renderer->free_samplers ||
        !DEKO_PoolAlloc(renderer, &renderer->data_pool, DEKO_MAX_IMAGES * sizeof(DkImageDescriptor),
                        DK_IMAGE_DESCRIPTOR_ALIGNMENT, &renderer->image_descriptors) ||
        !DEKO_PoolAlloc(renderer, &renderer->data_pool, DEKO_MAX_SAMPLERS * sizeof(DkSamplerDescriptor),
                        DK_SAMPLER_DESCRIPTOR_ALIGNMENT, &renderer->sampler_descriptors)) {
        DEKO_DestroyDevice(result);
        return NULL;
    }
    SDL_memset(DEKO_CpuAddr(&renderer->image_descriptors), 0, DEKO_MAX_IMAGES * sizeof(DkImageDescriptor));
    SDL_memset(DEKO_CpuAddr(&renderer->sampler_descriptors), 0, DEKO_MAX_SAMPLERS * sizeof(DkSamplerDescriptor));
    // (Handed out from 1 up: index 0 is what an unset binding reads.)
    for (Sint32 i = DEKO_MAX_IMAGES - 1; i >= 1; i -= 1) {
        renderer->free_images[renderer->num_free_images++] = i;
    }
    for (Sint32 i = DEKO_MAX_SAMPLERS - 1; i >= 1; i -= 1) {
        renderer->free_samplers[renderer->num_free_samplers++] = i;
    }

    renderer->props = SDL_CreateProperties();
    SDL_SetStringProperty(renderer->props, SDL_PROP_GPU_DEVICE_NAME_STRING, "NVIDIA Tegra X1");
    SDL_SetStringProperty(renderer->props, SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING, "deko3d");

    ASSIGN_DRIVER(DEKO)
    result->shader_formats = SDL_GPU_SHADERFORMAT_PRIVATE;
    return result;
}

SDL_GPUBootstrap PrivateGPUDriver = {
    "deko3d",
    DEKO_PrepareDriver,
    DEKO_CreateDevice
};

#endif // SDL_GPU_PRIVATE
