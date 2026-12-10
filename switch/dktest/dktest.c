// dktest: checks SDL_GPU's deko3d driver (switch/sdl) on a Switch, without the game.
//
// It draws into textures, reads them back and compares pixels, so the result does not need eyes:
// dktest.log beside the .nro has one PASS or FAIL line a check and a summary. Then it shows the
// pictures through SDL's 2D renderer (which draws with the same driver) until + is pressed, and
// logs the frame times.
//
// Built by switch/dktest/build.sh. docs/SWITCH.md "The renderers" says what to do with it.

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "dksh.h"

static FILE *g_log;
static int g_pass, g_fail;

static void log_line(const char *fmt, ...)
{
    char text[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    if (g_log) {
        fprintf(g_log, "%s\n", text);
        fflush(g_log);
    }
}

static void SDLCALL sdl_log(void *userdata, int category, SDL_LogPriority priority, const char *message)
{
    (void)userdata;
    log_line("sdl[%d,%d]: %s", category, (int)priority, message);
}

static void check(const char *what, bool ok, const char *fmt, ...)
{
    char detail[256] = "";
    if (fmt) {
        va_list args;
        va_start(args, fmt);
        vsnprintf(detail, sizeof detail, fmt, args);
        va_end(args);
    }
    log_line("%s %s%s%s", ok ? "PASS" : "FAIL", what, detail[0] ? ": " : "", detail);
    if (ok) {
        g_pass += 1;
    } else {
        g_fail += 1;
    }
}

typedef struct Vertex
{
    float x, y, z;
    float u, v;
    float r, g, b, a;
} Vertex;

typedef struct VertexUniforms
{
    float offset_scale[4];
} VertexUniforms;

typedef struct FragmentUniforms
{
    float tint[4];
    float mode[4];
} FragmentUniforms;

static SDL_GPUDevice *g_device;
static SDL_GPUShader *g_vs, *g_fs;
static SDL_GPUBuffer *g_vertices;
static SDL_GPUSampler *g_nearest, *g_linear;
static SDL_GPUTexture *g_any_texture;

enum
{
    kTriangle = 0,   // 3: the top left half of the target
    kQuad = 3,       // 6: the whole target, uv 0..1 from the top left
    kNearQuad = 9,   // 6: the whole target at depth 0.2, blue
    kFarQuad = 15,   // 6: the whole target at depth 0.8, red
    kVertexCount = 21
};

static const Vertex kVertices[kVertexCount] = {
    // (counter-clockwise on screen, y up)
    { -1, 1, 0.5f, 0, 0, 1, 0, 0, 1 }, { -1, -1, 0.5f, 0, 1, 1, 0, 0, 1 }, { 1, 1, 0.5f, 1, 0, 1, 0, 0, 1 },

    { -1, 1, 0.5f, 0, 0, 1, 1, 1, 1 }, { -1, -1, 0.5f, 0, 1, 1, 1, 1, 1 }, { 1, 1, 0.5f, 1, 0, 1, 1, 1, 1 },
    { 1, 1, 0.5f, 1, 0, 1, 1, 1, 1 }, { -1, -1, 0.5f, 0, 1, 1, 1, 1, 1 }, { 1, -1, 0.5f, 1, 1, 1, 1, 1, 1 },

    { -1, 1, 0.2f, 0, 0, 0, 0, 1, 1 }, { -1, -1, 0.2f, 0, 1, 0, 0, 1, 1 }, { 1, 1, 0.2f, 1, 0, 0, 0, 1, 1 },
    { 1, 1, 0.2f, 1, 0, 0, 0, 1, 1 }, { -1, -1, 0.2f, 0, 1, 0, 0, 1, 1 }, { 1, -1, 0.2f, 1, 1, 0, 0, 1, 1 },

    { -1, 1, 0.8f, 0, 0, 1, 0, 0, 1 }, { -1, -1, 0.8f, 0, 1, 1, 0, 0, 1 }, { 1, 1, 0.8f, 1, 0, 1, 0, 0, 1 },
    { 1, 1, 0.8f, 1, 0, 1, 0, 0, 1 }, { -1, -1, 0.8f, 0, 1, 1, 0, 0, 1 }, { 1, -1, 0.8f, 1, 1, 1, 0, 0, 1 },
};

static SDL_GPUTexture *make_texture(Uint32 w, Uint32 h, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage,
                                    SDL_GPUSampleCount samples, Uint32 levels)
{
    SDL_GPUTextureCreateInfo info;
    SDL_zero(info);
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = usage;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = levels;
    info.sample_count = samples;
    SDL_GPUTexture *t = SDL_CreateGPUTexture(g_device, &info);
    if (!t) {
        log_line("texture %ux%u format %d: %s", (unsigned)w, (unsigned)h, (int)format, SDL_GetError());
    }
    return t;
}

static SDL_GPUGraphicsPipeline *make_pipeline(SDL_GPUSampleCount samples, bool depth, SDL_GPUTextureFormat depth_format,
                                              bool blend)
{
    SDL_GPUGraphicsPipelineCreateInfo info;
    SDL_zero(info);
    SDL_GPUVertexBufferDescription buffer = { 0, sizeof(Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0 };
    SDL_GPUVertexAttribute attributes[3] = {
        { 0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, x) },
        { 1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, u) },
        { 2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, r) },
    };
    SDL_GPUColorTargetDescription target;
    SDL_zero(target);
    target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (blend) {
        target.blend_state.enable_blend = true;
        target.blend_state.color_blend_op = target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        target.blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        target.blend_state.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        target.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
        target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    }
    info.vertex_shader = g_vs;
    info.fragment_shader = g_fs;
    info.vertex_input_state.vertex_buffer_descriptions = &buffer;
    info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = attributes;
    info.vertex_input_state.num_vertex_attributes = 3;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_BACK;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.rasterizer_state.enable_depth_clip = true;
    info.multisample_state.sample_count = samples;
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    if (depth) {
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
        info.target_info.depth_stencil_format = depth_format;
        info.target_info.has_depth_stencil_target = true;
    }
    SDL_GPUGraphicsPipeline *p = SDL_CreateGPUGraphicsPipeline(g_device, &info);
    if (!p) {
        log_line("pipeline: %s", SDL_GetError());
    }
    return p;
}

// One level of a texture as RGBA bytes, top row first.
static bool read_back(SDL_GPUTexture *texture, Uint32 level, Uint32 w, Uint32 h, Uint8 *pixels)
{
    SDL_GPUTransferBufferCreateInfo info = { SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, w * h * 4, 0 };
    SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(g_device, &info);
    if (!transfer) {
        return false;
    }
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(g_device);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTextureRegion region = { texture, level, 0, 0, 0, 0, w, h, 1 };
    SDL_GPUTextureTransferInfo to = { transfer, 0, 0, 0 };
    SDL_DownloadFromGPUTexture(copy, &region, &to);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
    bool ok = fence != NULL;
    if (fence) {
        SDL_WaitForGPUFences(g_device, true, &fence, 1);
        SDL_ReleaseGPUFence(g_device, fence);
        const void *data = SDL_MapGPUTransferBuffer(g_device, transfer, false);
        if (data) {
            memcpy(pixels, data, (size_t)w * h * 4);
            SDL_UnmapGPUTransferBuffer(g_device, transfer);
        } else {
            ok = false;
        }
    }
    SDL_ReleaseGPUTransferBuffer(g_device, transfer);
    return ok;
}

static bool near_color(const Uint8 *p, int r, int g, int b, int a, int tolerance)
{
    return SDL_abs(p[0] - r) <= tolerance && SDL_abs(p[1] - g) <= tolerance && SDL_abs(p[2] - b) <= tolerance &&
           SDL_abs(p[3] - a) <= tolerance;
}

static void check_pixel(const char *what, const Uint8 *pixels, Uint32 w, Uint32 x, Uint32 y, int r, int g, int b, int a)
{
    const Uint8 *p = pixels + ((size_t)y * w + x) * 4;
    check(what, near_color(p, r, g, b, a, 3), "(%u,%u) is %d %d %d %d, wanted %d %d %d %d", (unsigned)x, (unsigned)y, p[0],
          p[1], p[2], p[3], r, g, b, a);
}

static void draw(SDL_GPURenderPass *pass, SDL_GPUCommandBuffer *cb, SDL_GPUGraphicsPipeline *pipeline, Uint32 first,
                 Uint32 count, const FragmentUniforms *fu, SDL_GPUTexture *texture, SDL_GPUSampler *sampler)
{
    const VertexUniforms vu = { { 0, 0, 1, 1 } };
    SDL_BindGPUGraphicsPipeline(pass, pipeline);
    SDL_GPUBufferBinding binding = { g_vertices, 0 };
    SDL_BindGPUVertexBuffers(pass, 0, &binding, 1);
    SDL_PushGPUVertexUniformData(cb, 0, &vu, sizeof vu);
    SDL_PushGPUFragmentUniformData(cb, 0, fu, sizeof *fu);
    // (Bound also when the draw does not sample: the shader names a sampler, and SDL's checks want every one bound.)
    SDL_GPUTextureSamplerBinding ts = { texture ? texture : g_any_texture, texture ? sampler : g_nearest };
    SDL_BindGPUFragmentSamplers(pass, 0, &ts, 1);
    SDL_DrawGPUPrimitives(pass, count, 1, first, 0);
}

static SDL_GPUTexture *g_show[4];
static const char *g_show_name[4] = { "triangle", "texture", "msaa 4x", "depth" };

static void run_checks(void)
{
    enum { N = 256 };
    static Uint8 pixels[N * N * 4];
    const FragmentUniforms plain = { { 1, 1, 1, 1 }, { 0, 0, 0, 0 } };
    const FragmentUniforms textured = { { 1, 1, 1, 1 }, { 1, 0, 0, 0 } };
    const FragmentUniforms half = { { 0.5f, 0.5f, 0.5f, 1 }, { 1, 0, 0, 0 } };
    const SDL_GPUTextureUsageFlags target_usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    const SDL_GPUTextureFormat rgba = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

    // The shaders and the vertices.
    SDL_GPUShaderCreateInfo si;
    SDL_zero(si);
    si.format = SDL_GPU_SHADERFORMAT_PRIVATE;
    si.entrypoint = "main";
    si.code = test_vert_dksh, si.code_size = sizeof test_vert_dksh, si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
    si.num_uniform_buffers = 1;
    g_vs = SDL_CreateGPUShader(g_device, &si);
    si.code = test_frag_dksh, si.code_size = sizeof test_frag_dksh, si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    si.num_samplers = 1;
    g_fs = SDL_CreateGPUShader(g_device, &si);
    check("shaders", g_vs && g_fs, "%s", (g_vs && g_fs) ? "" : SDL_GetError());
    if (!g_vs || !g_fs) {
        return;
    }

    SDL_GPUSamplerCreateInfo sampler_info;
    SDL_zero(sampler_info);
    sampler_info.address_mode_u = sampler_info.address_mode_v = sampler_info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_info.max_lod = 1000.0f;
    g_nearest = SDL_CreateGPUSampler(g_device, &sampler_info);
    sampler_info.min_filter = sampler_info.mag_filter = SDL_GPU_FILTER_LINEAR;
    sampler_info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    g_linear = SDL_CreateGPUSampler(g_device, &sampler_info);

    SDL_GPUBufferCreateInfo buffer_info = { SDL_GPU_BUFFERUSAGE_VERTEX, sizeof kVertices, 0 };
    g_vertices = SDL_CreateGPUBuffer(g_device, &buffer_info);
    // A 2x2 texture: red, green / blue, white. And a 64x64 one with mipmaps: left half red, right half blue.
    SDL_GPUTexture *small = make_texture(2, 2, rgba, SDL_GPU_TEXTUREUSAGE_SAMPLER, SDL_GPU_SAMPLECOUNT_1, 1);
    SDL_GPUTexture *mipped = make_texture(64, 64, rgba, target_usage, SDL_GPU_SAMPLECOUNT_1, 7);
    check("buffer, samplers, textures", g_vertices && g_nearest && g_linear && small && mipped, NULL);
    if (!g_vertices || !g_nearest || !g_linear || !small || !mipped) {
        return;
    }
    g_any_texture = small;
    {
        static Uint32 mip0[64 * 64];
        for (int i = 0; i < 64 * 64; ++i) {
            mip0[i] = (i % 64) < 32 ? 0xFF0000FFu : 0xFFFF0000u; // (bytes R G B A)
        }
        const Uint32 texels[4] = { 0xFF0000FFu, 0xFF00FF00u, 0xFFFF0000u, 0xFFFFFFFFu };
        const Uint32 size = sizeof kVertices + sizeof texels + sizeof mip0;
        SDL_GPUTransferBufferCreateInfo ti = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, size, 0 };
        SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(g_device, &ti);
        Uint8 *data = (Uint8 *)SDL_MapGPUTransferBuffer(g_device, transfer, false);
        memcpy(data, kVertices, sizeof kVertices);
        memcpy(data + sizeof kVertices, texels, sizeof texels);
        memcpy(data + sizeof kVertices + sizeof texels, mip0, sizeof mip0);
        SDL_UnmapGPUTransferBuffer(g_device, transfer);

        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(g_device);
        SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cb);
        SDL_GPUTransferBufferLocation from = { transfer, 0 };
        SDL_GPUBufferRegion to = { g_vertices, 0, sizeof kVertices };
        SDL_UploadToGPUBuffer(copy, &from, &to, false);
        SDL_GPUTextureTransferInfo tex_from = { transfer, sizeof kVertices, 0, 0 };
        SDL_GPUTextureRegion tex_to = { small, 0, 0, 0, 0, 0, 2, 2, 1 };
        SDL_UploadToGPUTexture(copy, &tex_from, &tex_to, false);
        SDL_GPUTextureTransferInfo mip_from = { transfer, sizeof kVertices + sizeof texels, 0, 0 };
        SDL_GPUTextureRegion mip_to = { mipped, 0, 0, 0, 0, 0, 64, 64, 1 };
        SDL_UploadToGPUTexture(copy, &mip_from, &mip_to, false);
        SDL_EndGPUCopyPass(copy);
        SDL_GenerateMipmapsForGPUTexture(cb, mipped);
        check("upload submit", SDL_SubmitGPUCommandBuffer(cb), "%s", SDL_GetError());
        SDL_ReleaseGPUTransferBuffer(g_device, transfer);
    }

    SDL_GPUGraphicsPipeline *flat = make_pipeline(SDL_GPU_SAMPLECOUNT_1, false, SDL_GPU_TEXTUREFORMAT_INVALID, false);
    check("pipeline", flat != NULL, NULL);
    if (!flat) {
        return;
    }

    // 1. A clear, then a triangle over the top left half.
    g_show[0] = make_texture(N, N, rgba, target_usage, SDL_GPU_SAMPLECOUNT_1, 1);
    if (g_show[0]) {
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(g_device);
        SDL_GPUColorTargetInfo color;
        SDL_zero(color);
        color.texture = g_show[0];
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        color.clear_color = (SDL_FColor){ 0.25f, 0.5f, 0.75f, 1.0f };
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cb, &color, 1, NULL);
        SDL_EndGPURenderPass(pass);
        SDL_SubmitGPUCommandBuffer(cb);
        if (read_back(g_show[0], 0, N, N, pixels)) {
            check_pixel("clear", pixels, N, 128, 128, 64, 128, 191, 255);
        } else {
            check("clear: read back", false, "%s", SDL_GetError());
        }

        cb = SDL_AcquireGPUCommandBuffer(g_device);
        color.load_op = SDL_GPU_LOADOP_LOAD;
        pass = SDL_BeginGPURenderPass(cb, &color, 1, NULL);
        draw(pass, cb, flat, kTriangle, 3, &plain, NULL, NULL);
        SDL_EndGPURenderPass(pass);
        SDL_SubmitGPUCommandBuffer(cb);
        if (read_back(g_show[0], 0, N, N, pixels)) {
            check_pixel("triangle, top left (y up, counter-clockwise front)", pixels, N, 40, 40, 255, 0, 0, 255);
            check_pixel("triangle, bottom right kept", pixels, N, 215, 215, 64, 128, 191, 255);
            check_pixel("triangle, top right corner", pixels, N, 200, 20, 255, 0, 0, 255);
        }
    }

    // 2. A 2x2 texture over the whole target (nearest), then the same at half the brightness in a scissor.
    g_show[1] = make_texture(N, N, rgba, target_usage, SDL_GPU_SAMPLECOUNT_1, 1);
    if (g_show[1]) {
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(g_device);
        SDL_GPUColorTargetInfo color;
        SDL_zero(color);
        color.texture = g_show[1];
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cb, &color, 1, NULL);
        draw(pass, cb, flat, kQuad, 6, &textured, small, g_nearest);
        const SDL_Rect scissor = { 96, 96, 64, 64 };
        SDL_SetGPUScissor(pass, &scissor);
        draw(pass, cb, flat, kQuad, 6, &half, mipped, g_linear);
        SDL_EndGPURenderPass(pass);
        SDL_SubmitGPUCommandBuffer(cb);
        if (read_back(g_show[1], 0, N, N, pixels)) {
            check_pixel("texture, top left texel", pixels, N, 32, 32, 255, 0, 0, 255);
            check_pixel("texture, top right texel", pixels, N, 224, 32, 0, 255, 0, 255);
            check_pixel("texture, bottom left texel", pixels, N, 32, 224, 0, 0, 255, 255);
            check_pixel("texture, bottom right texel", pixels, N, 224, 224, 255, 255, 255, 255);
            check_pixel("second uniform and texture, in the scissor (left)", pixels, N, 104, 128, 128, 0, 0, 255);
            check_pixel("second uniform and texture, in the scissor (right)", pixels, N, 152, 128, 0, 0, 128, 255);
            check_pixel("scissor edge kept", pixels, N, 90, 100, 255, 0, 0, 255);
        }
    }

    // 3. Mipmaps: the 2x2 level of the red and blue texture.
    if (read_back(mipped, 5, 2, 2, pixels)) {
        check_pixel("mipmap level 5, left", pixels, 2, 0, 0, 255, 0, 0, 255);
        check_pixel("mipmap level 5, right", pixels, 2, 1, 1, 0, 0, 255, 255);
    } else {
        check("mipmap: read back", false, "%s", SDL_GetError());
    }
    if (read_back(mipped, 6, 1, 1, pixels)) {
        check_pixel("mipmap level 6, the average", pixels, 1, 0, 0, 128, 0, 128, 255);
    }

    // 4. Four samples a pixel, resolved: the triangle's edge is a mix.
    g_show[2] = make_texture(N, N, rgba, target_usage, SDL_GPU_SAMPLECOUNT_1, 1);
    SDL_GPUTexture *msaa = make_texture(N, N, rgba, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, SDL_GPU_SAMPLECOUNT_4, 1);
    SDL_GPUGraphicsPipeline *flat4 = make_pipeline(SDL_GPU_SAMPLECOUNT_4, false, SDL_GPU_TEXTUREFORMAT_INVALID, false);
    check("msaa: texture and pipeline", g_show[2] && msaa && flat4, NULL);
    if (g_show[2] && msaa && flat4) {
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(g_device);
        SDL_GPUColorTargetInfo color;
        SDL_zero(color);
        color.texture = msaa;
        color.resolve_texture = g_show[2];
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_RESOLVE;
        color.clear_color = (SDL_FColor){ 0, 0, 0, 1 };
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cb, &color, 1, NULL);
        draw(pass, cb, flat4, kTriangle, 3, &plain, NULL, NULL);
        SDL_EndGPURenderPass(pass);
        SDL_SubmitGPUCommandBuffer(cb);
        if (read_back(g_show[2], 0, N, N, pixels)) {
            check_pixel("msaa, inside", pixels, N, 40, 40, 255, 0, 0, 255);
            check_pixel("msaa, outside", pixels, N, 215, 215, 0, 0, 0, 255);
            int mixed = 0;
            for (int i = 0; i < N; ++i) { // the diagonal from the bottom left to the top right
                const Uint8 *p = pixels + ((size_t)(N - 1 - i) * N + i) * 4;
                if (p[0] > 8 && p[0] < 247) {
                    mixed += 1;
                }
            }
            check("msaa, edge pixels mixed", mixed > N / 4, "%d of %d", mixed, N);
        } else {
            check("msaa: read back", false, "%s", SDL_GetError());
        }
    }

    // 5. Depth: the far red quad after the near blue one does not show. And a blit to half the size.
    g_show[3] = make_texture(N, N, rgba, target_usage, SDL_GPU_SAMPLECOUNT_1, 1);
    SDL_GPUTextureFormat depth_format = SDL_GPU_TEXTUREFORMAT_INVALID;
    const SDL_GPUTextureFormat depth_formats[3] = { SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREFORMAT_D24_UNORM,
                                                    SDL_GPU_TEXTUREFORMAT_D16_UNORM };
    for (int i = 0; i < 3; ++i) {
        if (SDL_GPUTextureSupportsFormat(g_device, depth_formats[i], SDL_GPU_TEXTURETYPE_2D,
                                         SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET)) {
            depth_format = depth_formats[i];
            break;
        }
    }
    SDL_GPUTexture *depth = depth_format != SDL_GPU_TEXTUREFORMAT_INVALID
                                ? make_texture(N, N, depth_format, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, SDL_GPU_SAMPLECOUNT_1, 1)
                                : NULL;
    SDL_GPUGraphicsPipeline *deep = depth ? make_pipeline(SDL_GPU_SAMPLECOUNT_1, true, depth_format, false) : NULL;
    check("depth: texture and pipeline", g_show[3] && depth && deep, "format %d", (int)depth_format);
    if (g_show[3] && depth && deep) {
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(g_device);
        SDL_GPUColorTargetInfo color;
        SDL_zero(color);
        color.texture = g_show[3];
        color.load_op = SDL_GPU_LOADOP_CLEAR;
        color.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo ds;
        SDL_zero(ds);
        ds.texture = depth;
        ds.clear_depth = 1.0f;
        ds.load_op = SDL_GPU_LOADOP_CLEAR;
        ds.store_op = SDL_GPU_STOREOP_DONT_CARE;
        ds.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
        ds.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cb, &color, 1, &ds);
        const SDL_GPUViewport left = { 0, 0, N / 2, N, 0.0f, 1.0f };
        SDL_SetGPUViewport(pass, &left);
        draw(pass, cb, deep, kNearQuad, 6, &plain, NULL, NULL);
        const SDL_GPUViewport whole = { 0, 0, N, N, 0.0f, 1.0f };
        SDL_SetGPUViewport(pass, &whole);
        draw(pass, cb, deep, kFarQuad, 6, &plain, NULL, NULL);
        SDL_EndGPURenderPass(pass);
        SDL_SubmitGPUCommandBuffer(cb);
        if (read_back(g_show[3], 0, N, N, pixels)) {
            check_pixel("depth, near quad kept (and the viewport's left half)", pixels, N, 64, 128, 0, 0, 255, 255);
            check_pixel("depth, far quad beside it", pixels, N, 192, 128, 255, 0, 0, 255);
        }

        SDL_GPUTexture *halved = make_texture(N / 2, N / 2, rgba, target_usage, SDL_GPU_SAMPLECOUNT_1, 1);
        if (halved) {
            cb = SDL_AcquireGPUCommandBuffer(g_device);
            SDL_GPUBlitInfo blit;
            SDL_zero(blit);
            blit.source.texture = g_show[3];
            blit.source.w = N, blit.source.h = N;
            blit.destination.texture = halved;
            blit.destination.w = N / 2, blit.destination.h = N / 2;
            blit.load_op = SDL_GPU_LOADOP_DONT_CARE;
            blit.filter = SDL_GPU_FILTER_LINEAR;
            SDL_BlitGPUTexture(cb, &blit);
            SDL_SubmitGPUCommandBuffer(cb);
            if (read_back(halved, 0, N / 2, N / 2, pixels)) {
                check_pixel("blit to half size, left", pixels, N / 2, 32, 64, 0, 0, 255, 255);
                check_pixel("blit to half size, right", pixels, N / 2, 96, 64, 255, 0, 0, 255);
            }
            SDL_ReleaseGPUTexture(g_device, halved);
        }
    }

    // 6. Many small uploads and draws in one command buffer, with buffers cycled: what a frame of the game does.
    {
        SDL_GPUTexture *busy = make_texture(N, N, rgba, target_usage, SDL_GPU_SAMPLECOUNT_1, 1);
        SDL_GPUBufferCreateInfo bi = { SDL_GPU_BUFFERUSAGE_VERTEX, 6 * sizeof(Vertex), 0 };
        SDL_GPUBuffer *dynamic = SDL_CreateGPUBuffer(g_device, &bi);
        SDL_GPUTransferBufferCreateInfo ti = { SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, 6 * sizeof(Vertex), 0 };
        SDL_GPUTransferBuffer *transfer = SDL_CreateGPUTransferBuffer(g_device, &ti);
        if (busy && dynamic && transfer) {
            SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(g_device);
            SDL_GPUColorTargetInfo color;
            SDL_zero(color);
            color.texture = busy;
            color.load_op = SDL_GPU_LOADOP_CLEAR;
            color.store_op = SDL_GPU_STOREOP_STORE;
            for (int step = 0; step < 16; ++step) {
                // A 16 pixel wide column, its red growing with the step.
                Vertex quad[6];
                memcpy(quad, kVertices + kQuad, sizeof quad);
                for (int i = 0; i < 6; ++i) {
                    quad[i].x = -1.0f + (float)(step + (quad[i].x > 0 ? 1 : 0)) / 8.0f;
                    quad[i].r = (float)(step * 16) / 255.0f, quad[i].g = 0, quad[i].b = 1;
                }
                memcpy(SDL_MapGPUTransferBuffer(g_device, transfer, true), quad, sizeof quad);
                SDL_UnmapGPUTransferBuffer(g_device, transfer);
                SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(cb);
                SDL_GPUTransferBufferLocation from = { transfer, 0 };
                SDL_GPUBufferRegion to = { dynamic, 0, sizeof quad };
                SDL_UploadToGPUBuffer(copy, &from, &to, true);
                SDL_EndGPUCopyPass(copy);
                SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(cb, &color, 1, NULL);
                const VertexUniforms vu = { { 0, 0, 1, 1 } };
                SDL_BindGPUGraphicsPipeline(pass, flat);
                SDL_GPUBufferBinding binding = { dynamic, 0 };
                SDL_BindGPUVertexBuffers(pass, 0, &binding, 1);
                SDL_PushGPUVertexUniformData(cb, 0, &vu, sizeof vu);
                SDL_PushGPUFragmentUniformData(cb, 0, &plain, sizeof plain);
                SDL_GPUTextureSamplerBinding ts = { g_any_texture, g_nearest };
                SDL_BindGPUFragmentSamplers(pass, 0, &ts, 1);
                SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
                SDL_EndGPURenderPass(pass);
                color.load_op = SDL_GPU_LOADOP_LOAD;
            }
            SDL_SubmitGPUCommandBuffer(cb);
            if (read_back(busy, 0, N, N, pixels)) {
                bool ok = true;
                int bad = -1;
                for (int step = 0; step < 16 && ok; ++step) {
                    const Uint8 *p = pixels + ((size_t)128 * N + step * 16 + 8) * 4;
                    ok = near_color(p, step * 16, 0, 255, 255, 3);
                    if (!ok) {
                        bad = step;
                    }
                }
                check("16 cycled uploads and passes in one command buffer", ok, "first wrong column %d", bad);
            }
        }
        if (transfer) {
            SDL_ReleaseGPUTransferBuffer(g_device, transfer);
        }
        if (dynamic) {
            SDL_ReleaseGPUBuffer(g_device, dynamic);
        }
        if (busy) {
            SDL_ReleaseGPUTexture(g_device, busy);
        }
    }
    check("idle", SDL_WaitForGPUIdle(g_device), NULL);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    g_log = fopen("dktest.log", "w");
    if (!g_log) {
        g_log = fopen("sdmc:/dktest.log", "w");
    }
    log_line("dktest: SDL_GPU on deko3d");
    SDL_SetLogOutputFunction(sdl_log, NULL);
    SDL_SetLogPriorities(SDL_LOG_PRIORITY_INFO);

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        log_line("SDL_Init: %s", SDL_GetError());
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow("dktest", 1280, 720, SDL_WINDOW_FULLSCREEN);
    check("window without EGL", window != NULL, "%s", window ? "" : SDL_GetError());
    if (window) {
        g_device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_PRIVATE, true, "deko3d");
    }
    check("device", g_device != NULL, "%s", g_device ? SDL_GetGPUDeviceDriver(g_device) : SDL_GetError());
    SDL_Renderer *renderer = g_device ? SDL_CreateGPURenderer(g_device, window) : NULL;
    check("2D renderer on the device", renderer != NULL, "%s", renderer ? SDL_GetRendererName(renderer) : SDL_GetError());

    if (renderer) {
        run_checks();
    }
    log_line("checks: %d passed, %d failed", g_pass, g_fail);

    if (renderer) {
        SDL_Texture *shown[4] = { NULL, NULL, NULL, NULL };
        for (int i = 0; i < 4; ++i) {
            if (!g_show[i]) {
                continue;
            }
            SDL_PropertiesID props = SDL_CreateProperties();
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_ABGR8888);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, 256);
            SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, 256);
            SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, g_show[i]);
            shown[i] = SDL_CreateTextureWithProperties(renderer, props);
            SDL_DestroyProperties(props);
        }
        SDL_Gamepad *pad = NULL;
        bool running = true;
        Uint64 last = SDL_GetTicksNS(), second = last;
        int frames = 0, seconds = 0;
        Uint64 worst = 0;
        float angle = 0;
        while (running) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                if (e.type == SDL_EVENT_QUIT) {
                    running = false;
                } else if (e.type == SDL_EVENT_GAMEPAD_ADDED && !pad) {
                    pad = SDL_OpenGamepad(e.gdevice.which);
                } else if (e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && e.gbutton.button == SDL_GAMEPAD_BUTTON_START) {
                    running = false;
                }
            }
            int w = 0, h = 0;
            SDL_GetRenderOutputSize(renderer, &w, &h);
            SDL_SetRenderDrawColor(renderer, 24, 24, 32, 255);
            SDL_RenderClear(renderer);
            for (int i = 0; i < 4; ++i) {
                const SDL_FRect at = { 40.0f + (float)i * 300.0f, 80.0f, 256.0f, 256.0f };
                if (shown[i]) {
                    SDL_RenderTexture(renderer, shown[i], NULL, &at);
                }
                SDL_SetRenderDrawColor(renderer, 255, 255, 255, 255);
                SDL_RenderDebugText(renderer, at.x, at.y - 14.0f, g_show_name[i]);
            }
            // A turning bar and lines: movement shows a stalled or torn picture.
            angle += 0.03f;
            SDL_SetRenderDrawColor(renderer, 255, 200, 40, 255);
            const float cx = (float)w * 0.5f, cy = (float)h * 0.72f;
            SDL_RenderLine(renderer, cx - 200.0f * SDL_cosf(angle), cy - 100.0f * SDL_sinf(angle), cx + 200.0f * SDL_cosf(angle),
                           cy + 100.0f * SDL_sinf(angle));
            const SDL_FRect box = { cx + 300.0f * SDL_cosf(angle * 0.5f) - 20.0f, cy - 20.0f, 40.0f, 40.0f };
            SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(renderer, 40, 200, 255, 128);
            SDL_RenderFillRect(renderer, &box);
            char text[128];
            SDL_snprintf(text, sizeof text, "dktest: %d passed, %d failed. %dx%d. + closes it; the log is dktest.log", g_pass,
                         g_fail, w, h);
            SDL_SetRenderDrawColor(renderer, g_fail ? 255 : 80, g_fail ? 80 : 255, 80, 255);
            SDL_RenderDebugText(renderer, 40.0f, 30.0f, text);
            SDL_RenderPresent(renderer);

            const Uint64 now = SDL_GetTicksNS();
            worst = SDL_max(worst, now - last);
            last = now;
            frames += 1;
            if (now - second >= SDL_NS_PER_SECOND) {
                if (seconds < 20) {
                    log_line("second %d: %d frames, longest %.2f ms", seconds, frames, (double)worst / 1e6);
                }
                seconds += 1, frames = 0, worst = 0, second = now;
            }
        }
        for (int i = 0; i < 4; ++i) {
            if (shown[i]) {
                SDL_DestroyTexture(shown[i]);
            }
        }
        if (pad) {
            SDL_CloseGamepad(pad);
        }
    }

    if (g_device) {
        SDL_WaitForGPUIdle(g_device);
    }
    if (renderer) {
        SDL_DestroyRenderer(renderer);
    }
    if (g_device) {
        SDL_DestroyGPUDevice(g_device);
    }
    if (window) {
        SDL_DestroyWindow(window);
    }
    SDL_Quit();
    log_line("closed");
    if (g_log) {
        fclose(g_log);
    }
    return g_fail ? 1 : 0;
}
