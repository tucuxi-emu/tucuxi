/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/canvas_gx2.h"

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cafeglsl/CafeGLSLCompiler.h>
#include <coreinit/core.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/thread.h>
#include <gx2/draw.h>
#include <gx2/mem.h>
#include <gx2/registers.h>
#include <gx2/utils.h>

/* Mesa's compiler recurses deeply (vm/shader_compiler.h). */
#define COMPILE_STACK (1024u * 1024u)

const char vm_canvas_vertex_glsl[] =
   "#version 450\n"
   "layout(location = 0) in vec2 in_position;\n"
   "layout(location = 1) in vec2 in_coord;\n"
   "layout(location = 2) in vec4 in_color;\n"
   "layout(location = 0) out vec4 color;\n"
   "layout(location = 1) out vec2 coord;\n"
   "void main()\n"
   "{\n"
   "   gl_Position = vec4(in_position, 0.0, 1.0);\n"
   "   color = in_color;\n"
   "   coord = in_coord;\n"
   "}\n";

const char vm_canvas_pixel_glsl[] =
   "#version 450\n"
   "layout(location = 0) in vec4 color;\n"
   "layout(location = 1) in vec2 coord;\n"
   "layout(location = 0) out vec4 result;\n"
   "layout(binding = 0) uniform sampler2D picture;\n"
   "void main()\n"
   "{\n"
   "   result = texture(picture, coord) * color;\n"
   "}\n";

/* The compile, on a thread of its own for its stack. */
typedef struct compile_job
{
   vm_canvas_gx2 *gx2;
   bool compiled;
   char log[256];
} compile_job;

static int
compile_main(int argc, void *argv)
{
   (void) argc;
   compile_job *job = argv;
   InitGLSLCompiler();
   job->compiled = CompileShaderPair(vm_canvas_vertex_glsl, vm_canvas_pixel_glsl, GLSL_COMPILE_BLOCK,
                                     &job->gx2->vertex, &job->gx2->pixel, job->log,
                                     (int) sizeof(job->log),
                                     GLSL_COMPILER_FLAG_NONE) != GLSL_SHADER_MODE_ERROR;
   DestroyGLSLCompiler();
   return 0;
}

static bool
compile(vm_canvas_gx2 *gx2, char *error, size_t error_size)
{
   static OSThread thread;
   static compile_job job;
   memset(&job, 0, sizeof(job));
   job.gx2 = gx2;
   uint8_t *stack = memalign(16, COMPILE_STACK);
   /* On the caller's core, which waits: nothing else can be using GX2. */
   if (!stack || !OSCreateThread(&thread, compile_main, 1, (char *) &job, stack + COMPILE_STACK,
                                 COMPILE_STACK, OSGetThreadPriority(OSGetCurrentThread()),
                                 (OSThreadAttributes) (OS_THREAD_ATTRIB_AFFINITY_CPU0
                                                       << OSGetCoreId()))) {
      snprintf(error, error_size, "no thread to compile shaders");
      free(stack);
      return false;
   }
   OSSetThreadName(&thread, "tucuxi canvas shader");
   OSResumeThread(&thread);
   int result = 0;
   OSJoinThread(&thread, &result);
   free(stack);
   if (!job.compiled) {
      snprintf(error, error_size, "shader: %s", job.log);
      return false;
   }
   return true;
}

static int32_t
attribute(const GX2VertexShader *shader, const char *name)
{
   for (uint32_t i = 0; i < shader->attribVarCount; i++) {
      if (strcmp(shader->attribVars[i].name, name) == 0) {
         return (int32_t) shader->attribVars[i].location;
      }
   }
   return -1;
}

/* Tell the vertex shader where a vertex holds each input. */
static bool
make_fetch_shader(vm_canvas_gx2 *gx2)
{
   static const struct
   {
      const char *name;
      uint32_t offset;
      GX2AttribFormat format;
      uint32_t mask;
   } inputs[3] = {
      { "in_position", offsetof(vm_canvas_vertex, x), GX2_ATTRIB_FORMAT_FLOAT_32_32,
        GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1) },
      { "in_coord", offsetof(vm_canvas_vertex, u), GX2_ATTRIB_FORMAT_FLOAT_32_32,
        GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_0, GX2_SQ_SEL_1) },
      { "in_color", offsetof(vm_canvas_vertex, color), GX2_ATTRIB_FORMAT_FLOAT_32_32_32_32,
        GX2_SEL_MASK(GX2_SQ_SEL_X, GX2_SQ_SEL_Y, GX2_SQ_SEL_Z, GX2_SQ_SEL_W) },
   };
   GX2AttribStream streams[3];
   memset(streams, 0, sizeof(streams));
   for (unsigned i = 0; i < 3; i++) {
      const int32_t location = attribute(gx2->vertex, inputs[i].name);
      if (location < 0) {
         return false;
      }
      streams[i].location = (uint32_t) location;
      streams[i].buffer = 0;
      streams[i].offset = inputs[i].offset;
      streams[i].format = inputs[i].format;
      streams[i].type = GX2_ATTRIB_INDEX_PER_VERTEX;
      streams[i].mask = inputs[i].mask;
      streams[i].endianSwap = GX2_ENDIAN_SWAP_DEFAULT;
   }
   const uint32_t size = GX2CalcFetchShaderSizeEx(3, GX2_FETCH_SHADER_TESSELLATION_NONE,
                                                  GX2_TESSELLATION_MODE_DISCRETE);
   gx2->fetch_program = memalign(GX2_SHADER_PROGRAM_ALIGNMENT, size);
   if (!gx2->fetch_program) {
      return false;
   }
   GX2InitFetchShaderEx(&gx2->fetch, gx2->fetch_program, 3, streams,
                        GX2_FETCH_SHADER_TESSELLATION_NONE, GX2_TESSELLATION_MODE_DISCRETE);
   GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, gx2->fetch_program, size);
   return true;
}

static bool
make_texture(vm_canvas_texture *out, uint32_t width, uint32_t height, GX2SurfaceFormat format,
             uint32_t texel_size, uint32_t component_map)
{
   GX2Texture *texture = &out->texture;
   GX2Surface *surface = &texture->surface;
   surface->dim = GX2_SURFACE_DIM_TEXTURE_2D;
   surface->width = width;
   surface->height = height;
   surface->depth = 1;
   surface->mipLevels = 1;
   surface->format = format;
   surface->aa = GX2_AA_MODE1X;
   surface->use = GX2_SURFACE_USE_TEXTURE;
   surface->tileMode = GX2_TILE_MODE_LINEAR_ALIGNED; /* rows the CPU can write */
   texture->viewNumMips = 1;
   texture->viewNumSlices = 1;
   texture->compMap = component_map;
   GX2CalcSurfaceSizeAndAlignment(surface);
   GX2InitTextureRegs(texture);
   surface->image =
      MEMAllocFromDefaultHeapEx(surface->imageSize, (int32_t) surface->alignment);
   if (!surface->image) {
      return false;
   }
   memset(surface->image, 0, surface->imageSize);
   out->pixels = surface->image;
   out->width = width;
   out->height = height;
   out->pitch = surface->pitch * texel_size;
   out->changed = true;
   return true;
}

/* The rest, once the shaders are there. */
static bool
set_up(vm_canvas_gx2 *gx2, uint32_t glyph_side, uint32_t image_width, uint32_t image_height,
       char *error, size_t error_size)
{
   /* CafeGLSL leaves the programs in the data cache (lib/README.md). */
   GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, gx2->vertex->program, gx2->vertex->size);
   GX2Invalidate(GX2_INVALIDATE_MODE_CPU_SHADER, gx2->pixel->program, gx2->pixel->size);
   bool found = false;
   for (uint32_t i = 0; i < gx2->pixel->samplerVarCount; i++) {
      if (strcmp(gx2->pixel->samplerVars[i].name, "picture") == 0) {
         gx2->sampler_location = gx2->pixel->samplerVars[i].location;
         found = true;
      }
   }
   if (!found || !make_fetch_shader(gx2)) {
      snprintf(error, error_size, "the shader's inputs are not as expected");
      vm_canvas_gx2_free(gx2);
      return false;
   }
   /* Coverage is alpha, with white for the colour. */
   if (!make_texture(&gx2->glyphs, glyph_side, glyph_side, GX2_SURFACE_FORMAT_UNORM_R8, 1u,
                     GX2_COMP_MAP(GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_1, GX2_SQ_SEL_R)) ||
       !make_texture(&gx2->images, image_width, image_height,
                     GX2_SURFACE_FORMAT_UNORM_R8_G8_B8_A8, 4u,
                     GX2_COMP_MAP(GX2_SQ_SEL_R, GX2_SQ_SEL_G, GX2_SQ_SEL_B, GX2_SQ_SEL_A))) {
      snprintf(error, error_size, "no memory for textures");
      vm_canvas_gx2_free(gx2);
      return false;
   }
   GX2InitSampler(&gx2->sampler, GX2_TEX_CLAMP_MODE_CLAMP, GX2_TEX_XY_FILTER_MODE_LINEAR);
   return true;
}

bool
vm_canvas_gx2_init(vm_canvas_gx2 *gx2, uint32_t glyph_side, uint32_t image_width,
                   uint32_t image_height, char *error, size_t error_size)
{
   memset(gx2, 0, sizeof(*gx2));
   if (!compile(gx2, error, error_size)) {
      vm_canvas_gx2_free(gx2);
      return false;
   }
   return set_up(gx2, glyph_side, image_width, image_height, error, error_size);
}

bool
vm_canvas_gx2_init_compiled(vm_canvas_gx2 *gx2, GX2VertexShader *vertex, GX2PixelShader *pixel,
                            uint32_t glyph_side, uint32_t image_width, uint32_t image_height,
                            char *error, size_t error_size)
{
   memset(gx2, 0, sizeof(*gx2));
   gx2->vertex = vertex;
   gx2->pixel = pixel;
   return set_up(gx2, glyph_side, image_width, image_height, error, error_size);
}

vm_canvas_vertex *
vm_canvas_gx2_alloc_vertices(uint32_t count)
{
   return MEMAllocFromDefaultHeapEx(count * sizeof(vm_canvas_vertex),
                                    GX2_VERTEX_BUFFER_ALIGNMENT);
}

void
vm_canvas_gx2_free_vertices(vm_canvas_vertex *vertices)
{
   if (vertices) {
      MEMFreeToDefaultHeap(vertices);
   }
}

static void
update_texture(vm_canvas_texture *texture)
{
   if (texture->changed) {
      GX2Invalidate(GX2_INVALIDATE_MODE_CPU_TEXTURE, texture->texture.surface.image,
                    texture->texture.surface.imageSize);
      texture->changed = false;
   }
}

void
vm_canvas_gx2_draw(vm_canvas_gx2 *gx2, vm_canvas *canvas)
{
   if (canvas->used == 0) {
      return;
   }
   const float scale_x = 2.0f / (float) canvas->width;
   const float scale_y = -2.0f / (float) canvas->height;
   for (uint32_t i = 0; i < canvas->used; i++) {
      vm_canvas_vertex *vertex = &canvas->vertices[i];
      vertex->x = vertex->x * scale_x - 1.0f;
      vertex->y = vertex->y * scale_y + 1.0f;
   }
   const uint32_t size = canvas->used * sizeof(vm_canvas_vertex);
   GX2Invalidate(GX2_INVALIDATE_MODE_CPU_ATTRIBUTE_BUFFER, canvas->vertices, size);
   update_texture(&gx2->glyphs);
   update_texture(&gx2->images);

   GX2SetViewport(0.0f, 0.0f, (float) canvas->width, (float) canvas->height, 0.0f, 1.0f);
   GX2SetDepthOnlyControl(FALSE, FALSE, GX2_COMPARE_FUNC_ALWAYS);
   GX2SetCullOnlyControl(GX2_FRONT_FACE_CCW, FALSE, FALSE);
   GX2SetColorControl(GX2_LOGIC_OP_COPY, 0x01, FALSE, TRUE);
   GX2SetTargetChannelMasks(GX2_CHANNEL_MASK_RGBA, 0, 0, 0, 0, 0, 0, 0);
   GX2SetBlendControl(GX2_RENDER_TARGET_0, GX2_BLEND_MODE_SRC_ALPHA,
                      GX2_BLEND_MODE_INV_SRC_ALPHA, GX2_BLEND_COMBINE_MODE_ADD, TRUE,
                      GX2_BLEND_MODE_ONE, GX2_BLEND_MODE_INV_SRC_ALPHA,
                      GX2_BLEND_COMBINE_MODE_ADD);
   GX2SetShaderMode(GX2_SHADER_MODE_UNIFORM_BLOCK);
   GX2SetFetchShader(&gx2->fetch);
   GX2SetVertexShader(gx2->vertex);
   GX2SetPixelShader(gx2->pixel);
   GX2SetPixelSampler(&gx2->sampler, gx2->sampler_location);
   GX2SetAttribBuffer(0, size, sizeof(vm_canvas_vertex), canvas->vertices);
   for (uint32_t i = 0; i < canvas->batch_count; i++) {
      const vm_canvas_batch *batch = &canvas->batches[i];
      GX2SetScissor(batch->clip_x, batch->clip_y, batch->clip_width, batch->clip_height);
      GX2SetPixelTexture(batch->source == VM_CANVAS_GLYPHS ? &gx2->glyphs.texture
                                                           : &gx2->images.texture,
                         gx2->sampler_location);
      GX2DrawEx(GX2_PRIMITIVE_MODE_TRIANGLES, batch->count, batch->first, 1);
   }
   GX2SetScissor(0, 0, canvas->width, canvas->height);
}

static void
free_texture(vm_canvas_texture *texture)
{
   if (texture->texture.surface.image) {
      MEMFreeToDefaultHeap(texture->texture.surface.image);
   }
}

void
vm_canvas_gx2_free(vm_canvas_gx2 *gx2)
{
   FreeShaders(gx2->vertex, gx2->pixel);
   free(gx2->fetch_program);
   free_texture(&gx2->glyphs);
   free_texture(&gx2->images);
   memset(gx2, 0, sizeof(*gx2));
}
