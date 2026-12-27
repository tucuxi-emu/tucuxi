/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief GX2 replay of normalized GX frames, with TEV shaders.
 */

#include "gx/gx2_renderer.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <gx2/draw.h>
#include <gx2/clear.h>
#include <gx2/enum.h>
#include <gx2/event.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/sampler.h>
#include <gx2/swap.h>
#include <gx2/shaders.h>
#include <gx2/state.h>
#include <gx2/texture.h>
#include <gx2/utils.h>

#include <coreinit/memdefaultheap.h>
#include <gx2r/draw.h>

#include "gx/cull.h"
#include "gx/efb_textures.h"
#include "gx/shader_id.h"
#include "gx/tev_glsl.h"
#include "gx/texture_image.h"

/* Bytes per state uniform block (GX2_UNIFORM_BLOCK_ALIGNMENT). */
#define UNIFORM_STRIDE 256u
/* Bytes per vertex in the coordinate buffer: eight vec3. */
/** Bytes of one texture coordinate set (s, t, q) in the coordinate pool. */
#define COORD_SET_SIZE (3u * sizeof(float))
/* The vertex buffer holds gx_frame_vertex as it is. */
#define POSITION_OFFSET offsetof(gx_frame_vertex, position)
#define COLOR0_OFFSET offsetof(gx_frame_vertex, color)
#define COLOR1_OFFSET offsetof(gx_frame_vertex, color1)
/* Vertex shader inputs before the coordinates: position and two colours. */
#define FIXED_STREAMS 3u
/* Arena alignment for texture images: a multiple of several GX2 surface
 * alignments. An image whose own alignment is larger gets its own. */
#define ARENA_ALIGN 0x2000u
/* Where fill_texture() builds a mip pyramid, unused while only level 0 is
 * uploaded: the largest RGBA8 pyramid is a third of the image again. */
#define MIP_SCRATCH (GX_TEXTURE_MAX_SIDE * GX_TEXTURE_MAX_SIDE * 4u / 2u)

static uint8_t s_mip_scratch[MIP_SCRATCH] __attribute__((aligned(64)));
static gx_texture_level s_levels[GX_TEXTURE_MAX_LEVELS];

static GX2PrimitiveMode
primitive_mode(uint32_t primitive)
{
   switch (primitive) {
   case GX_PRIMITIVE_QUADS:
   case GX_PRIMITIVE_QUADS_2:
      return GX2_PRIMITIVE_MODE_QUADS;
   case GX_PRIMITIVE_TRIANGLE_STRIP:
      return GX2_PRIMITIVE_MODE_TRIANGLE_STRIP;
   case GX_PRIMITIVE_TRIANGLE_FAN:
      return GX2_PRIMITIVE_MODE_TRIANGLE_FAN;
   case GX_PRIMITIVE_LINES:
      return GX2_PRIMITIVE_MODE_LINES;
   case GX_PRIMITIVE_LINE_STRIP:
      return GX2_PRIMITIVE_MODE_LINE_STRIP;
   case GX_PRIMITIVE_POINTS:
      return GX2_PRIMITIVE_MODE_POINTS;
   case GX_PRIMITIVE_TRIANGLES:
   default:
      return GX2_PRIMITIVE_MODE_TRIANGLES;
   }
}

static bool
create_buffer(GX2RBuffer *buffer, uint32_t element_size, uint32_t elements)
{
   memset(buffer, 0, sizeof(*buffer));
   buffer->flags = GX2R_RESOURCE_BIND_VERTEX_BUFFER | GX2R_RESOURCE_USAGE_CPU_READ |
                   GX2R_RESOURCE_USAGE_CPU_WRITE | GX2R_RESOURCE_USAGE_GPU_READ;
   buffer->elemSize = element_size;
   buffer->elemCount = elements;
   return GX2RCreateBuffer(buffer);
}

/* Describe a `width` x `height` RGBA8 linear texture with `levels` mip
 * levels (no image yet). */
static void
describe_texture(GX2Texture *texture, uint32_t width, uint32_t height, uint32_t levels)
{
   memset(texture, 0, sizeof(*texture));
   texture->surface.dim = GX2_SURFACE_DIM_TEXTURE_2D;
   texture->surface.width = width;
   texture->surface.height = height;
   texture->surface.depth = 1;
   texture->surface.mipLevels = (uint8_t) levels;
   texture->surface.format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
   texture->surface.aa = GX2_AA_MODE1X;
   texture->surface.use = GX2_SURFACE_USE_TEXTURE;
   texture->surface.tileMode = GX2_TILE_MODE_LINEAR_ALIGNED;
   texture->viewNumMips = levels;
   texture->viewNumSlices = 1;
   texture->compMap = 0x00010203u; /* R, G, B, A */
   GX2CalcSurfaceSizeAndAlignment(&texture->surface);
   GX2InitTextureRegs(texture);
}

/* Allocate a surface's image and mips from the default heap. */
static bool
alloc_surface(GX2Surface *surface)
{
   const uint32_t size = surface->imageSize + surface->mipmapSize;
   if (size == 0) {
      return false;
   }
   surface->image = MEMAllocFromDefaultHeapEx(size, (int32_t) surface->alignment);
   if (!surface->image) {
      return false;
   }
   if (surface->mipmapSize) {
      surface->mipmaps = (uint8_t *) surface->image + surface->imageSize;
   }
   return true;
}

static void
free_surface(GX2Surface *surface)
{
   if (surface->image) {
      MEMFreeToDefaultHeap(surface->image);
      surface->image = NULL;
      surface->mipmaps = NULL;
   }
}

/* The offscreen 640x528 EFB colour and depth targets. */
static bool
efb_init(gx2_renderer *renderer)
{
   memset(&renderer->efb, 0, sizeof(renderer->efb));
   GX2Surface *color = &renderer->efb.surface;
   color->dim = GX2_SURFACE_DIM_TEXTURE_2D;
   color->width = GX2_RENDERER_EFB_WIDTH;
   color->height = GX2_RENDERER_EFB_HEIGHT;
   color->depth = 1;
   color->mipLevels = 1;
   color->format = GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8;
   color->aa = GX2_AA_MODE1X;
   color->use = (GX2SurfaceUse) (GX2_SURFACE_USE_COLOR_BUFFER | GX2_SURFACE_USE_TEXTURE);
   color->tileMode = GX2_TILE_MODE_DEFAULT;
   GX2CalcSurfaceSizeAndAlignment(color);
   if (!alloc_surface(color)) {
      return false;
   }
   renderer->efb.viewNumSlices = 1;
   GX2InitColorBufferRegs(&renderer->efb);

   memset(&renderer->efb_depth, 0, sizeof(renderer->efb_depth));
   GX2Surface *depth = &renderer->efb_depth.surface;
   depth->dim = GX2_SURFACE_DIM_TEXTURE_2D;
   depth->width = GX2_RENDERER_EFB_WIDTH;
   depth->height = GX2_RENDERER_EFB_HEIGHT;
   depth->depth = 1;
   depth->mipLevels = 1;
   depth->format = GX2_SURFACE_FORMAT_FLOAT_D24_S8;
   depth->aa = GX2_AA_MODE1X;
   depth->use = GX2_SURFACE_USE_DEPTH_BUFFER;
   depth->tileMode = GX2_TILE_MODE_DEFAULT;
   GX2CalcSurfaceSizeAndAlignment(depth);
   if (!alloc_surface(depth)) {
      free_surface(color);
      return false;
   }
   renderer->efb_depth.viewNumSlices = 1;
   renderer->efb_depth.depthClear = 1.0f;
   renderer->efb_clear_depth = 1.0f;
   GX2InitDepthBufferRegs(&renderer->efb_depth);

   /* Set up here, outside any render block; it becomes current only in
    * efb_begin(), and the caller's next Begin call sets its own. */
   renderer->efb_context = memalign(GX2_CONTEXT_STATE_ALIGNMENT, sizeof(GX2ContextState));
   if (!renderer->efb_context) {
      free_surface(depth);
      free_surface(color);
      return false;
   }
   GX2SetupContextStateEx(renderer->efb_context, TRUE);

   renderer->efb_ready = true;
   return true;
}

/* Copy linear RGBA8 rows into the texture's pitched image. */
static void
fill_rows(uint8_t *image, uint32_t pitch_bytes, uint32_t width, uint32_t height,
          const uint8_t *rgba)
{
   const uint32_t row = width * 4u;
   for (uint32_t y = 0; y < height; y++) {
      memcpy(image + y * pitch_bytes, rgba + y * row, row);
   }
}

/* Fill a texture's image from linear RGBA8 level 0, generating levels 1 and
 * up as a box filter of the one before. */
static void
fill_texture(GX2Texture *texture, const uint8_t *rgba)
{
   const uint32_t levels = texture->surface.mipLevels;
   const uint32_t pitch = texture->surface.pitch * 4u;
   if (levels <= 1u) {
      fill_rows(texture->surface.image, pitch, texture->surface.width,
                texture->surface.height, rgba);
      return;
   }
   /* Levels are laid end to end (row-padded by the pitch), smallest last, so
    * nothing has to be read back. Each is filtered from the previous. */
   const unsigned count = gx_texture_mip_chain(texture->surface.width, texture->surface.height,
                                              s_levels, GX_TEXTURE_MAX_LEVELS);
   const unsigned chain = count < levels ? count : levels;
   const uint8_t *previous = rgba;
   size_t offset = 0;
   size_t scratch_used = 0;
   for (unsigned level = 0; level < chain; level++) {
      const size_t bytes = (size_t) s_levels[level].width * s_levels[level].height * 4u;
      if (level != 0u) {
         if (scratch_used + bytes > sizeof(s_mip_scratch) ||
             !gx_texture_mip_down(previous, s_levels[level - 1].width,
                                  s_levels[level - 1].height, s_mip_scratch + scratch_used,
                                  s_levels[level].width, s_levels[level].height)) {
            break;
         }
         previous = s_mip_scratch + scratch_used;
         scratch_used += bytes;
      }
      fill_rows(texture->surface.image + offset, pitch, s_levels[level].width,
                s_levels[level].height, previous);
      offset += bytes;
   }
}

bool
gx2_renderer_init(gx2_renderer *renderer, const void *gsh)
{
   if (!renderer || !gsh) {
      return false;
   }
   memset(renderer, 0, sizeof(*renderer));
   if (!WHBGfxLoadGFDShaderGroup(&renderer->group, 0, gsh)) {
      return false;
   }
   static const uint8_t white_texel[4] = { 255, 255, 255, 255 };
   describe_texture(&renderer->white, 1, 1, 1);
   renderer->white.surface.image =
      memalign(renderer->white.surface.alignment, renderer->white.surface.imageSize);
   if (!WHBGfxInitShaderAttribute(&renderer->group, "aPosition", 0, POSITION_OFFSET,
                                  GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32) ||
       !WHBGfxInitShaderAttribute(&renderer->group, "aColour", 0, COLOR0_OFFSET,
                                  GX2_ATTRIB_FORMAT_UNORM_8_8_8_8) ||
       !WHBGfxInitFetchShader(&renderer->group) ||
       !create_buffer(&renderer->vertices, sizeof(gx_frame_vertex), GX_FRAME_MAX_VERTICES) ||
       !create_buffer(&renderer->coords, COORD_SET_SIZE, GX_FRAME_MAX_TEXCOORD_SETS) ||
       !renderer->white.surface.image) {
      gx2_renderer_free(renderer);
      return false;
   }
   fill_texture(&renderer->white, white_texel);
   GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, renderer->white.surface.image,
                 renderer->white.surface.imageSize);
   /* Everything the frame loop needs is allocated now, so drawing never
    * waits on the allocator, whose lock the compile thread holds much of
    * the time. */
   renderer->uniforms = memalign(GX2_UNIFORM_BLOCK_ALIGNMENT,
                                 GX_FRAME_MAX_STATES * UNIFORM_STRIDE);
   renderer->texture_arena = memalign(0x1000, GX2_RENDERER_TEXTURE_ARENA);
   gx_arena_init(&renderer->arena, GX2_RENDERER_TEXTURE_ARENA);
   bool fetch_ok = true;
   for (unsigned n = 0; n < GX2_RENDERER_VERTEX_SHADERS; n++) {
      renderer->fetch_sizes[n] = GX2CalcFetchShaderSizeEx(
         FIXED_STREAMS + n, GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
      renderer->fetch_programs[n] =
         memalign(GX2_SHADER_PROGRAM_ALIGNMENT, renderer->fetch_sizes[n]);
      fetch_ok = fetch_ok && renderer->fetch_programs[n];
   }
   if (!renderer->uniforms || !renderer->texture_arena || !fetch_ok ||
       !efb_init(renderer)) {
      gx2_renderer_free(renderer);
      return false;
   }
   renderer->ready = true;
   return true;
}

/* Location of a vertex shader input, or -1. */
static int32_t
attrib_location(const GX2VertexShader *shader, const char *name)
{
   for (uint32_t i = 0; i < shader->attribVarCount; i++) {
      if (strcmp(shader->attribVars[i].name, name) == 0) {
         return (int32_t) shader->attribVars[i].location;
      }
   }
   return -1;
}

bool
gx2_renderer_set_tev(gx2_renderer *renderer, gx_shader_cache *cache,
                     GX2VertexShader *const vertex[GX2_RENDERER_VERTEX_SHADERS])
{
   if (!renderer || !renderer->ready || !cache || !vertex) {
      return false;
   }
   for (unsigned n = 0; n < GX2_RENDERER_VERTEX_SHADERS; n++) {
      if (!vertex[n]) {
         return false;
      }
      /* Buffer 0 the frame's vertices, 1 their coordinates. */
      GX2AttribStream streams[FIXED_STREAMS + GX_FRAME_TEXCOORDS];
      memset(streams, 0, sizeof(streams));
      const int32_t position = attrib_location(vertex[n], "in_position");
      const int32_t color = attrib_location(vertex[n], "in_color0");
      const int32_t color1 = attrib_location(vertex[n], "in_color1");
      if (position < 0 || color < 0 || color1 < 0) {
         return false;
      }
      for (unsigned s = 0; s < FIXED_STREAMS + n; s++) {
         GX2AttribStream *stream = &streams[s];
         stream->type = GX2_ATTRIB_INDEX_PER_VERTEX;
         stream->mask = 0x00010203u; /* x, y, z, w */
         stream->endianSwap = GX2_ENDIAN_SWAP_DEFAULT;
         if (s == 0) {
            stream->location = (uint32_t) position;
            stream->buffer = 0;
            stream->format = GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32;
         } else if (s == 1) {
            stream->location = (uint32_t) color;
            stream->buffer = 0;
            stream->offset = COLOR0_OFFSET;
            stream->format = GX2_ATTRIB_FORMAT_UNORM_8_8_8_8;
         } else if (s == 2) {
            stream->location = (uint32_t) color1;
            stream->buffer = 0;
            stream->offset = COLOR1_OFFSET;
            stream->format = GX2_ATTRIB_FORMAT_UNORM_8_8_8_8;
         } else {
            char name[16];
            snprintf(name, sizeof(name), "in_coord%u", s - FIXED_STREAMS);
            const int32_t coord = attrib_location(vertex[n], name);
            if (coord < 0) {
               return false;
            }
            stream->location = (uint32_t) coord;
            stream->buffer = 1;
            stream->offset = (s - FIXED_STREAMS) * 3u * sizeof(float);
            stream->format = GX2_ATTRIB_FORMAT_FLOAT_32_32_32;
            stream->mask = 0x00010205u; /* x, y, z, 1 */
         }
      }
      const uint32_t size = renderer->fetch_sizes[n];
      GX2InitFetchShaderEx(&renderer->fetch[n], renderer->fetch_programs[n],
                           FIXED_STREAMS + n, streams,
                           GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
      GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, renderer->fetch_programs[n], size);
      renderer->vertex[n] = vertex[n];
   }
   renderer->cache = cache;
   renderer->tev = true;
   /* A frame uploaded before now has no shader lookups; resolve them, or a
    * program that draws one frame and stops would never leave the fallback. */
   for (uint32_t s = 0; s < renderer->state_count; s++) {
      gx_shader_id id;
      gx_shader_id_from_state(&renderer->states[s], &id);
      renderer->shaders[s] = gx_shader_cache_request(cache, &id, GX_SHADER_SOURCE_OBSERVED);
   }
   return true;
}

static uint32_t
align_up(uint32_t value, uint32_t alignment)
{
   return (value + alignment - 1u) / alignment * alignment;
}

/* The texture held in a cache slot, or NULL unless the cache entry, the key
 * and the GX2 image all agree. */
static GX2Texture *
held_texture(gx2_renderer *renderer, uint32_t slot, const gx_texture_image_key *key)
{
   if (!renderer->texture_cache) {
      return NULL;
   }
   const gx_texture_cache_entry *entry = gx_texture_cache_get(renderer->texture_cache, slot);
   if (!entry || !entry->used || !gx_texture_image_of_equal(&entry->key, key)) {
      return NULL;
   }
   GX2Texture *texture = &renderer->textures[slot];
   if (!texture->surface.image || texture->surface.width != key->width ||
       texture->surface.height != key->height || texture->surface.mipLevels != entry->levels) {
      return NULL;
   }
   return texture;
}

static void
arena_release(gx2_renderer *renderer, const uint8_t *image)
{
   gx_arena_release(&renderer->arena, (uint32_t) (image - renderer->texture_arena));
}

/* Drop a renderer texture slot: its image, its GX2 state and its cache
 * entry (so the guest-side build decodes the image again next frame). */
static void
release_texture(gx2_renderer *renderer, uint32_t slot)
{
   GX2Texture *texture = &renderer->textures[slot];
   if (texture->surface.image) {
      arena_release(renderer, texture->surface.image);
   }
   memset(texture, 0, sizeof(*texture));
   if (renderer->texture_cache) {
      gx_texture_cache_drop(renderer->texture_cache, slot);
   }
}

/* Describe the texture in a slot and find it image memory: keep the memory
 * when the sizes agree, otherwise take new space and return the old. */
static GX2Texture *
prepare_texture(gx2_renderer *renderer, uint32_t slot, uint32_t width, uint32_t height,
                uint8_t levels)
{
   GX2Texture *texture = &renderer->textures[slot];
   void *const image = texture->surface.image;
   const bool reuse = image && texture->surface.width == width &&
                      texture->surface.height == height &&
                      texture->surface.mipLevels == levels;
   describe_texture(texture, width, height, levels);
   if (reuse) {
      /* describe_texture() cleared the struct; keep the allocation. */
      texture->surface.image = image;
      return texture;
   }
   if (image) {
      arena_release(renderer, image);
   }
   const uint32_t alignment = align_up(
      texture->surface.alignment ? texture->surface.alignment : 1u, ARENA_ALIGN);
   const uint32_t offset =
      gx_arena_reserve(&renderer->arena, texture->surface.imageSize, alignment);
   texture->surface.image =
      offset == GX_ARENA_NONE ? NULL : renderer->texture_arena + offset;
   if (!texture->surface.image) {
      texture->surface.width = 0;
      return NULL;
   }
   return texture;
}

/* Give a new image its GPU memory and level 0: dropped first if it does not
 * fit, by evicting the least recently used held images. NULL if it cannot
 * fit at all; the slot is then empty and binds the white fallback. */
static GX2Texture *
upload_new_texture(gx2_renderer *renderer, uint32_t slot, const gx_frame_texture *source,
                   const uint8_t *texels)
{
   /* Mip levels need the GX2 surface's mip arena and per-level pitch/offset;
    * until that upload lands, sample level 0 rather than write a chain the
    * surface does not describe. */
   const uint8_t wanted = 1;
   GX2Texture *texture = prepare_texture(renderer, slot, source->map.width,
                                         source->map.height, wanted);
   while (!texture) {
      /* Find the oldest held slot that is not this one and free it. One the
       * cache has dropped is no use to anybody: free that first. */
      const gx_texture_cache_entry *oldest = NULL;
      uint32_t oldest_slot = 0;
      bool found = false;
      for (uint32_t i = 0; i < GX2_RENDERER_TEXTURES; i++) {
         const gx_texture_cache_entry *entry =
            renderer->texture_cache ? gx_texture_cache_get(renderer->texture_cache, i) : NULL;
         if (i == slot || (!entry && !renderer->textures[i].surface.image)) {
            continue;
         }
         if (!entry) {
            found = true;
            oldest_slot = i;
            break;
         }
         if (!oldest || entry->stamp < oldest->stamp) {
            found = true;
            oldest = entry;
            oldest_slot = i;
         }
      }
      if (!found) {
         break; /* Nothing else to free: too big for the arena. */
      }
      release_texture(renderer, oldest_slot);
      renderer->texture_evictions++;
      texture = prepare_texture(renderer, slot, source->map.width, source->map.height, wanted);
   }
   if (!texture) {
      return NULL;
   }
   fill_texture(texture, texels);
   GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, texture->surface.image,
                 texture->surface.imageSize);
   renderer->texture_uploads++;
   if (wanted > 1u) {
      renderer->mip_levels += wanted;
   }
   if (renderer->texture_cache) {
      gx_texture_cache_set_levels(renderer->texture_cache, slot, wanted);
   }
   return texture;
}

/* Take the frame's textures: confirm the images the cache says are held,
 * re-upload one whose mip count changed, and upload new ones. Textures the
 * frame does not sample stay held. The renderer's texture array is indexed
 * by the cache slot the frame's build assigned each image (which need not
 * be its index in the frame's list). */
static void
upload_textures(gx2_renderer *renderer, const gx_frame_textures *textures)
{
   if (!textures || textures->count == 0) {
      return;
   }
   const uint32_t count =
      textures->count > GX2_RENDERER_TEXTURES ? GX2_RENDERER_TEXTURES : textures->count;
   if (textures->count > count) {
      renderer->texture_evictions += textures->count - count;
   }
   for (uint32_t i = 0; i < count; i++) {
      const gx_frame_texture *source = &textures->textures[i];
      const uint32_t slot = source->cache_slot;
      gx_texture_image_key key;
      if (source->state == GX_FRAME_TEXTURE_EFB || slot >= GX2_RENDERER_TEXTURES ||
          !gx_texture_image_of(&source->map, &key)) {
         continue;
      }
      if (source->state == GX_FRAME_TEXTURE_CACHED) {
         GX2Texture *held = held_texture(renderer, slot, &key);
         if (held) {
            renderer->texture_reuses++;
         } else {
            /* The cache promised it but the slot does not hold it: draw
             * white rather than sample another image. */
            release_texture(renderer, slot);
         }
         continue;
      }
      const uint8_t *texels = gx_frame_texture_texels(textures, source);
      if (texels) {
         upload_new_texture(renderer, slot, source, texels);
      } else if (source->decoded) {
         /* Decoded with an empty pool: a caller that built without one. */
         release_texture(renderer, slot);
      } else {
         /* Undecodable, or no room in the guest pool. A held image at
          * another address must not be sampled as this one. */
         release_texture(renderer, slot);
      }
   }
}


/* Unlock a vertex buffer, flushing only the `used` bytes written: the
 * buffers hold a whole frame's worth, mostly unused. */
static void
unlock_used(GX2RBuffer *buffer, void *data, uint32_t used)
{
   if (!data) {
      return;
   }
   GX2RUnlockBufferEx(buffer, (GX2RResourceFlags) (GX2R_RESOURCE_DISABLE_CPU_INVALIDATE |
                                                   GX2R_RESOURCE_DISABLE_GPU_INVALIDATE));
   if (used) {
      GX2Invalidate((GX2InvalidateMode) (GX2_INVALIDATE_MODE_CPU |
                                         GX2_INVALIDATE_MODE_ATTRIBUTE_BUFFER),
                    data, used);
   }
}

static void
draw_draws(gx2_renderer *renderer, uint32_t first, uint32_t end, const gx_screen_view *view);

/* The offscreen EFB as a target: all of it, pixel for pixel. */
static const gx_screen_view k_efb_view = {
   .picture = { 0.0f, 0.0f, GX_SCREEN_EFB_WIDTH, GX_SCREEN_EFB_HEIGHT },
   .viewport = { 0.0f, 0.0f, GX_SCREEN_EFB_WIDTH, GX_SCREEN_EFB_HEIGHT },
   .pixel_width = 1.0f,
   .pixel_height = 1.0f,
};

/* Make the offscreen EFB the target. GX2's clears and surface copies
 * overwrite the GPU state on hardware, so this follows each of them. */
static void
efb_begin(gx2_renderer *renderer)
{
   GX2SetContextState(renderer->efb_context);
   GX2SetColorBuffer(&renderer->efb, GX2_RENDER_TARGET_0);
   GX2SetDepthBuffer(&renderer->efb_depth);
   GX2SetViewport(0.0f, 0.0f, (float) GX2_RENDERER_EFB_WIDTH,
                  (float) GX2_RENDERER_EFB_HEIGHT, 0.0f, 1.0f);
   GX2SetScissor(0, 0, GX2_RENDERER_EFB_WIDTH, GX2_RENDERER_EFB_HEIGHT);
   /* Clip-space depth is [-w, w] (see gx_xf_transform_position). */
   GX2SetRasterizerClipControlEx(TRUE, TRUE, FALSE);
   GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
}

/* Clear the EFB to the guest's colour: it shows in what is copied from it. */
static void
efb_clear(gx2_renderer *renderer)
{
   const float *c = renderer->efb_clear;
   GX2SetContextState(renderer->efb_context);
   GX2ClearColor(&renderer->efb, c[0], c[1], c[2], c[3]);
   GX2ClearDepthStencilEx(&renderer->efb_depth, renderer->efb_clear_depth, 0,
                          GX2_CLEAR_FLAGS_BOTH);
   efb_begin(renderer);
}

/* The clear a copy asks for: AR and GB hold two bytes each. */
static void
note_clear(gx2_renderer *renderer, const gx_efb_copy *copy)
{
   renderer->efb_clear[0] = (float) (copy->clear_ar & 0xFFu) / 255.0f;
   renderer->efb_clear[1] = (float) ((copy->clear_gb >> 8) & 0xFFu) / 255.0f;
   renderer->efb_clear[2] = (float) (copy->clear_gb & 0xFFu) / 255.0f;
   renderer->efb_clear[3] = (float) ((copy->clear_ar >> 8) & 0xFFu) / 255.0f;
   renderer->efb_clear_depth = (float) (copy->clear_z & 0xFFFFFFu) / 16777215.0f;
}

/* Copy a part of the EFB into the texture of a slot. */
static void
copy_to_texture(gx2_renderer *renderer, const gx_efb_copy *copy, uint8_t slot)
{
   if (slot >= GX_EFB_TEXTURES) {
      renderer->efb_copies_failed++;
      return;
   }
   GX2Texture *texture = &renderer->efb_textures[slot];
   GX2Surface *surface = &texture->surface;
   if (surface->width != copy->width || surface->height != copy->height) {
      free_surface(surface);
      memset(texture, 0, sizeof(*texture));
      surface->dim = GX2_SURFACE_DIM_TEXTURE_2D;
      surface->width = copy->width;
      surface->height = copy->height;
      surface->depth = 1;
      surface->mipLevels = 1;
      surface->format = renderer->efb.surface.format;
      surface->aa = GX2_AA_MODE1X;
      surface->use = renderer->efb.surface.use;
      surface->tileMode = GX2_TILE_MODE_DEFAULT;
      GX2CalcSurfaceSizeAndAlignment(surface);
      if (!alloc_surface(surface)) {
         memset(texture, 0, sizeof(*texture));
         renderer->efb_copies_failed++;
         return;
      }
      texture->viewNumMips = 1;
      texture->viewNumSlices = 1;
   }
   /* An EFB or a texture without alpha reads as opaque (component 5 is 1). */
   const bool alpha = copy->efb_format == 1u && gx_efb_copy_texture_format(copy) != 4u;
   texture->compMap = alpha ? 0x00010203u : 0x00010205u;
   GX2InitTextureRegs(texture);

   GX2Rect from = { copy->src_x, copy->src_y, copy->src_x + copy->width,
                    copy->src_y + copy->height };
   GX2Point to = { 0, 0 };
   GX2Invalidate((GX2InvalidateMode) (GX2_INVALIDATE_MODE_COLOR_BUFFER |
                                      GX2_INVALIDATE_MODE_TEXTURE),
                 renderer->efb.surface.image, renderer->efb.surface.imageSize);
   GX2CopySurfaceEx(&renderer->efb.surface, 0, 0, surface, 0, 0, 1, &from, &to);
   GX2Invalidate((GX2InvalidateMode) (GX2_INVALIDATE_MODE_COLOR_BUFFER |
                                      GX2_INVALIDATE_MODE_TEXTURE),
                 surface->image, surface->imageSize);
   efb_begin(renderer);
   renderer->efb_copies++;
}

/* Carry out the next copy: make its texture, then clear if it says so. */
static void
do_copy(gx2_renderer *renderer)
{
   const gx_efb_copy *copy = &renderer->copies[renderer->copies_done];
   if (!copy->to_xfb) {
      copy_to_texture(renderer, copy, renderer->copy_slot[renderer->copies_done]);
   }
   if (copy->clear) {
      note_clear(renderer, copy);
      efb_clear(renderer);
   }
   renderer->copies_done++;
}

/* Take a new frame's copies. Those that show the picture of the frame before
 * are made now, while that frame is still uploaded. */
static void
take_copies(gx2_renderer *renderer, const gx_frame *frame, const gx_frame_textures *textures)
{
   renderer->copy_count = 0;
   renderer->copies_done = 0;
   renderer->copies_continue = false;
   if (!frame || !textures) {
      return;
   }
   memcpy(renderer->copies, frame->copies, frame->copy_count * sizeof(frame->copies[0]));
   memcpy(renderer->copy_slot, textures->copy_slot, sizeof(renderer->copy_slot));
   renderer->copy_count = frame->copy_count;
   if (!gx_frame_copies_previous(frame)) {
      return;
   }
   efb_clear(renderer);
   draw_draws(renderer, renderer->shown_first, renderer->draw_count, &k_efb_view);
   while (renderer->copies_done < renderer->copy_count &&
          renderer->copies[renderer->copies_done].draw_index == 0) {
      do_copy(renderer);
   }
   renderer->copies_continue = true;
   GX2DrawDone();
}

/* The number of copies up to the last one to a texture. */
static uint32_t
copies_needed(const gx2_renderer *renderer)
{
   uint32_t needed = renderer->copy_count;
   while (needed > renderer->copies_done && renderer->copies[needed - 1u].to_xfb) {
      needed--;
   }
   return needed;
}

bool
gx2_renderer_copies_due(const gx2_renderer *renderer)
{
   return renderer && renderer->ready && copies_needed(renderer) > renderer->copies_done;
}

bool
gx2_renderer_copies_ready(const gx2_renderer *renderer)
{
   if (!renderer->tev) {
      return false; /* No shader compiler yet. */
   }
   const uint32_t needed = copies_needed(renderer);
   const uint32_t draws = needed ? renderer->copies[needed - 1u].draw_index : 0;
   for (uint32_t i = 0; i < draws && i < renderer->draw_count; i++) {
      const uint32_t s = renderer->draws[i].state;
      const gx_shader_entry *entry = s < renderer->state_count ? renderer->shaders[s] : NULL;
      if (entry && (entry->status == GX_SHADER_PENDING || entry->status == GX_SHADER_MISSING)) {
         return false;
      }
   }
   return true;
}

void
gx2_renderer_make_copies(gx2_renderer *renderer)
{
   if (!gx2_renderer_copies_due(renderer)) {
      return;
   }
   const uint32_t needed = copies_needed(renderer);
   uint32_t next = 0;
   if (renderer->copies_continue) {
      efb_begin(renderer);
   } else {
      efb_clear(renderer);
   }
   while (renderer->copies_done < needed) {
      const uint32_t end = renderer->copies[renderer->copies_done].draw_index;
      draw_draws(renderer, next, end, &k_efb_view);
      next = end;
      do_copy(renderer);
   }
   GX2DrawDone();
}

void
gx2_renderer_upload(gx2_renderer *renderer, const gx_frame *frame,
                    const gx_frame_textures *textures, gx_texture_cache *texture_cache)
{
   if (!renderer || !renderer->ready) {
      return;
   }
   renderer->texture_cache = texture_cache;
   /* The GPU may still read last frame's buffers and textures. */
   GX2DrawDone();
   take_copies(renderer, frame, textures);
   renderer->draw_count = 0;
   renderer->state_count = 0;
   renderer->shown_first = 0;
   if (!frame || frame->vertex_count == 0) {
      return;
   }

   gx_frame_vertex *vertices = GX2RLockBufferEx(&renderer->vertices, 0);
   float *coords = GX2RLockBufferEx(&renderer->coords, 0);
   if (vertices && coords) {
      /* The pools are uploaded as they are: each draw binds its own part. */
      memcpy(vertices, frame->vertices, frame->vertex_count * sizeof(frame->vertices[0]));
      memcpy(coords, frame->texcoords, frame->texcoord_count * COORD_SET_SIZE);
      memcpy(renderer->draws, frame->draws, frame->draw_count * sizeof(frame->draws[0]));
      renderer->draw_count = frame->draw_count;
      renderer->shown_first = frame->shown_first;
   }
   unlock_used(&renderer->vertices, vertices,
               frame->vertex_count * sizeof(frame->vertices[0]));
   unlock_used(&renderer->coords, coords, frame->texcoord_count * COORD_SET_SIZE);

   /* States: shader lookups (new shaders are queued for compiling),
    * uniforms and textures. */
   const uint32_t states =
      frame->state_count > GX_FRAME_MAX_STATES ? GX_FRAME_MAX_STATES : frame->state_count;
   memcpy(renderer->states, frame->states, states * sizeof(frame->states[0]));
   for (uint32_t s = 0; s < states; s++) {
      renderer->shaders[s] = NULL;
      if (renderer->tev) {
         gx_shader_id id;
         gx_shader_id_from_state(&frame->states[s], &id);
         renderer->shaders[s] =
            gx_shader_cache_request(renderer->cache, &id, GX_SHADER_SOURCE_OBSERVED);
      }
      gx_tev_uniforms uniforms;
      gx_tev_uniforms_from_state(&frame->states[s], &uniforms);
      gx_tev_uniforms_write(&uniforms, renderer->uniforms + s * UNIFORM_STRIDE);
      if (textures) {
         for (unsigned map = 0; map < GX_TEXMAPS; map++) {
            const uint8_t index = textures->index[s][map];
            uint8_t place = GX_FRAME_NO_TEXTURE;
            if (index < textures->count) {
               const gx_frame_texture *texture = &textures->textures[index];
               if (texture->state == GX_FRAME_TEXTURE_EFB) {
                  place = (uint8_t) (GX2_RENDERER_TEXTURES + texture->cache_slot);
               } else if (texture->cache_slot < GX2_RENDERER_TEXTURES) {
                  place = (uint8_t) texture->cache_slot;
               }
            }
            renderer->texture_of[s][map] = place;
         }
      } else {
         memset(renderer->texture_of[s], GX_FRAME_NO_TEXTURE, GX_TEXMAPS);
      }
   }
   if (states) {
      GX2Invalidate((GX2InvalidateMode) (GX2_INVALIDATE_MODE_CPU | GX2_INVALIDATE_MODE_UNIFORM_BLOCK),
                    renderer->uniforms,
                    states * UNIFORM_STRIDE);
   }
   renderer->state_count = states;
   upload_textures(renderer, textures);
   if (!gx2_renderer_copies_due(renderer)) {
      /* Nothing to draw off the screen, but the next frame starts with the
       * colour this one clears to. */
      for (uint32_t i = renderer->copies_done; i < renderer->copy_count; i++) {
         if (renderer->copies[i].clear) {
            note_clear(renderer, &renderer->copies[i]);
         }
      }
   }
}

/* GX blend factor (BP 0x41) to GX2. As a source factor, 2 and 3 mean the
 * destination colour; as a destination factor, the source colour. */
static GX2BlendMode
blend_factor(uint8_t factor, bool source)
{
   switch (factor & 7u) {
   case 0: return GX2_BLEND_MODE_ZERO;
   case 1: return GX2_BLEND_MODE_ONE;
   case 2: return source ? GX2_BLEND_MODE_DST_COLOR : GX2_BLEND_MODE_SRC_COLOR;
   case 3: return source ? GX2_BLEND_MODE_INV_DST_COLOR : GX2_BLEND_MODE_INV_SRC_COLOR;
   case 4: return GX2_BLEND_MODE_SRC_ALPHA;
   case 5: return GX2_BLEND_MODE_INV_SRC_ALPHA;
   case 6: return GX2_BLEND_MODE_DST_ALPHA;
   default: return GX2_BLEND_MODE_INV_DST_ALPHA;
   }
}

/* Depth test and blending from a draw state. */
static void
apply_state(const gx_draw_state *state)
{
   /* GX writes depth only when the test is on. Compare functions share
    * their encoding (NEVER..ALWAYS) with GX2. */
   GX2SetDepthOnlyControl(state->depth.test, state->depth.test && state->depth.update,
                          (GX2CompareFunction) (state->depth.func & 7u));

   const gx_blend_mode *blend = &state->blend;
   if (blend->blend && !blend->logic_op) {
      if (blend->subtract) {
         /* Subtractive blending is dst - src; the factors are ignored. */
         GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_ONE,
                            GX2_BLEND_COMBINE_MODE_REV_SUB, FALSE, GX2_BLEND_MODE_ONE,
                            GX2_BLEND_MODE_ZERO, GX2_BLEND_COMBINE_MODE_ADD);
      } else {
         GX2SetBlendControl(GX2_RENDER_TARGET_0, blend_factor(blend->source, true),
                            blend_factor(blend->destination, false),
                            GX2_BLEND_COMBINE_MODE_ADD, FALSE, GX2_BLEND_MODE_ONE,
                            GX2_BLEND_MODE_ZERO, GX2_BLEND_COMBINE_MODE_ADD);
      }
      GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x01, FALSE, TRUE);
   } else {
      GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x00, FALSE, TRUE);
   }
   const GX2ChannelMask mask =
      (GX2ChannelMask) ((blend->color_update ? 0x7u : 0u) | (blend->alpha_update ? 0x8u : 0u));
   GX2SetTargetChannelMasks(mask, 0, 0, 0, 0, 0, 0, 0);
}

/* Bind a state's textures to the sampler slots its shader expects. */
static void
bind_textures(gx2_renderer *renderer, uint32_t state_index, const GX2PixelShader *shader)
{
   const gx_draw_state *state = &renderer->states[state_index];
   uint8_t slots[GX_TEXMAPS];
   gx_shader_texmap_slots(state, slots);
   for (unsigned map = 0; map < GX_TEXMAPS; map++) {
      if (slots[map] == 0xFF) {
         continue;
      }
      char name[16];
      snprintf(name, sizeof(name), "tex%u", slots[map]);
      int32_t location = -1;
      for (uint32_t i = 0; i < shader->samplerVarCount; i++) {
         if (strcmp(shader->samplerVars[i].name, name) == 0) {
            location = (int32_t) shader->samplerVars[i].location;
         }
      }
      if (location < 0) {
         continue;
      }
      const uint8_t slot = renderer->texture_of[state_index][map];
      const GX2Texture *texture = &renderer->white;
      if (slot < GX2_RENDERER_TEXTURES && renderer->textures[slot].surface.width != 0) {
         texture = &renderer->textures[slot];
      } else if (slot >= GX2_RENDERER_TEXTURES &&
                 slot < GX2_RENDERER_TEXTURES + GX_EFB_TEXTURES &&
                 renderer->efb_textures[slot - GX2_RENDERER_TEXTURES].surface.width != 0) {
         texture = &renderer->efb_textures[slot - GX2_RENDERER_TEXTURES];
      } else {
         renderer->missing_textures++;
      }
      /* GX wrap: 0 clamp, 1 repeat, 2 mirror. GX's min filter values are
       * 0 near, 1 linear, 2 near-mip-near, 3 linear-mip-near, 4
       * near-mip-linear, 5 trilinear: bit 0 is the base filter, bits 1-2
       * choose the mip filter. */
      static const GX2TexClampMode wrap[4] = {
         GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_CLAMP_MODE_WRAP, GX2_TEX_CLAMP_MODE_MIRROR,
         GX2_TEX_CLAMP_MODE_CLAMP,
      };
      const gx_texture_map *m = &state->maps[map];
      GX2Sampler sampler;
      GX2InitSampler(&sampler, GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_LINEAR);
      GX2InitSamplerClamping(&sampler, wrap[m->wrap_s & 3u], wrap[m->wrap_t & 3u],
                             GX2_TEX_CLAMP_MODE_CLAMP);
      GX2InitSamplerXYFilter(&sampler,
                             m->mag_filter ? GX2_TEX_XY_FILTER_MODE_LINEAR
                                           : GX2_TEX_XY_FILTER_MODE_POINT,
                             (m->min_filter & 1u) ? GX2_TEX_XY_FILTER_MODE_LINEAR
                                                  : GX2_TEX_XY_FILTER_MODE_POINT,
                             GX2_TEX_ANISO_RATIO_NONE);
      const GX2TexMipFilterMode mip_filter =
         m->min_filter >= 4u ? GX2_TEX_MIP_FILTER_MODE_LINEAR
         : m->min_filter >= 2u ? GX2_TEX_MIP_FILTER_MODE_POINT
                               : GX2_TEX_MIP_FILTER_MODE_NONE;
      GX2InitSamplerZMFilter(&sampler, GX2_TEX_Z_FILTER_MODE_POINT, mip_filter);
      /* GX's LOD range is fixed point 4.4; GX2's is float. A texture with no
       * mips is sampled at level 0 whatever the range says. */
      const bool mips = texture->surface.mipLevels > 1u;
      GX2InitSamplerLOD(&sampler, mips ? m->min_lod / 16.0f : 0.0f,
                        mips ? m->max_lod / 16.0f : 0.0f, 0.0f);
      GX2SetPixelTexture(texture, (uint32_t) location);
      GX2SetPixelSampler(&sampler, (uint32_t) location);
   }
}

/* Line and point sizes, which GX2 counts in pixels of the target. */
static void
set_sizes(const gx_sizes *sizes, const gx_screen_view *view)
{
   const float unit = 1.0f / (float) GX_SIZE_PIXEL;
   const float width = (float) sizes->point * unit * view->pixel_width;
   const float height = (float) sizes->point * unit * view->pixel_height;
   const float smaller =
      view->pixel_width < view->pixel_height ? view->pixel_width : view->pixel_height;
   GX2SetPointSize(width, height);
   GX2SetPointLimits(width < height ? width : height, width < height ? height : width);
   GX2SetLineWidth((float) sizes->line * unit * smaller);
}

/* Bind the frame's vertex pools and emit draws `first` to `end` (not
 * included) into the current target. */
static void
draw_draws(gx2_renderer *renderer, uint32_t first, uint32_t end, const gx_screen_view *view)
{
   const gx_draw_state *before = NULL; /* whose scissor and sizes are set */
   bool visible = false;
   for (uint32_t i = first; i < end && i < renderer->draw_count; i++) {
      const gx_frame_draw *draw = &renderer->draws[i];
      const uint32_t s = draw->state < renderer->state_count ? draw->state : 0;
      const gx_draw_state *state = &renderer->states[s];
      if (!before || memcmp(&before->scissor, &state->scissor, sizeof(state->scissor)) != 0) {
         gx_screen_rect box;
         visible = gx_screen_scissor(view, &state->scissor, &box);
         if (visible) {
            GX2SetScissor((uint32_t) box.x, (uint32_t) box.y, (uint32_t) box.width,
                          (uint32_t) box.height);
         }
      }
      if (!before || memcmp(&before->sizes, &state->sizes, sizeof(state->sizes)) != 0) {
         set_sizes(&state->sizes, view);
      }
      before = state;
      if (!visible) {
         continue;
      }
      apply_state(state);
      gx_cull_rules cull;
      gx_cull_rules_for(state->gen.cull_mode, &cull);
      GX2SetCullOnlyControl(cull.face, cull.cull_front, cull.cull_back);

      const gx_shader_entry *entry = renderer->state_count ? renderer->shaders[s] : NULL;
      if (renderer->tev && entry && entry->status == GX_SHADER_READY) {
         const GX2PixelShader *pixel = entry->shader;
         const unsigned coords = state->texcoords < GX2_RENDERER_VERTEX_SHADERS
                                    ? state->texcoords
                                    : GX2_RENDERER_VERTEX_SHADERS - 1u;
         GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_BLOCK);
         GX2SetFetchShader(&renderer->fetch[coords]);
         GX2SetVertexShader(renderer->vertex[coords]);
         GX2SetPixelShader(pixel);
         const GX2UniformBlock *block = GX2GetPixelUniformBlock(pixel, "TevState");
         if (block) {
            GX2SetPixelUniformBlock(block->offset, GX_TEV_UNIFORM_BYTES,
                                    renderer->uniforms + s * UNIFORM_STRIDE);
         }
         bind_textures(renderer, s, pixel);
         renderer->tev_draws++;
      } else {
         GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_REGISTER);
         GX2SetFetchShader(&renderer->group.fetchShader);
         GX2SetVertexShader(renderer->group.vertexShader);
         GX2SetPixelShader(renderer->group.pixelShader);
         renderer->fallback_draws++;
      }
      /* Each draw binds its own vertices and coordinates and draws from 0:
       * its coordinate sets are packed with its state's count as stride. */
      GX2RSetAttributeBuffer(&renderer->vertices, 0, renderer->vertices.elemSize,
                             draw->first * renderer->vertices.elemSize);
      if (state->texcoords > 0) {
         GX2RSetAttributeBuffer(&renderer->coords, 1, state->texcoords * COORD_SET_SIZE,
                                draw->texcoord_first * COORD_SET_SIZE);
      }
      GX2DrawEx(primitive_mode(draw->primitive), draw->count, 0, 1);
   }
}

void
gx2_renderer_draw(gx2_renderer *renderer, const GX2ColorBuffer *target,
                  const GX2DepthBuffer *depth, const gx_screen_view *view)
{
   if (!renderer || !renderer->ready || renderer->draw_count == 0 || !target || !depth ||
       !view) {
      return;
   }
   const gx_screen_rect *picture = &view->picture;
   const gx_screen_rect *viewport = &view->viewport;
   GX2SetColorBuffer((GX2ColorBuffer *) target, GX2_RENDER_TARGET_0);
   GX2SetDepthBuffer((GX2DepthBuffer *) depth);
   GX2SetViewport(viewport->x, viewport->y, viewport->width, viewport->height, 0.0f, 1.0f);
   /* The EFB's unused lines are outside the picture. */
   GX2SetScissor((uint32_t) picture->x, (uint32_t) picture->y, (uint32_t) picture->width,
                 (uint32_t) picture->height);
   /* Clip-space depth is [-w, w] (see gx_xf_transform_position). */
   GX2SetRasterizerClipControlEx(TRUE, TRUE, FALSE);
   GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
   draw_draws(renderer, renderer->shown_first, renderer->draw_count, view);
}

void
gx2_renderer_free(gx2_renderer *renderer)
{
   if (!renderer) {
      return;
   }
   if (renderer->vertices.buffer) {
      GX2RDestroyBufferEx(&renderer->vertices, 0);
   }
   if (renderer->coords.buffer) {
      GX2RDestroyBufferEx(&renderer->coords, 0);
   }
   for (unsigned n = 0; n < GX2_RENDERER_VERTEX_SHADERS; n++) {
      free(renderer->fetch_programs[n]);
   }
   free(renderer->texture_arena);
   free(renderer->white.surface.image);
   free(renderer->uniforms);
   for (unsigned n = 0; n < GX_EFB_TEXTURES; n++) {
      free_surface(&renderer->efb_textures[n].surface);
   }
   free_surface(&renderer->efb.surface);
   free_surface(&renderer->efb_depth.surface);
   free(renderer->efb_context);
   memset(renderer->textures, 0, sizeof(renderer->textures));
   WHBGfxFreeShaderGroup(&renderer->group);
   memset(renderer, 0, sizeof(*renderer));
}
