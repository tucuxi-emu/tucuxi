/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/gpu.h"

/* Write-gather pipe address libogc writes GX commands to. */
#define PIPE 0xCC008000u

typedef struct gpu_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_irq irq;
   uint8_t capture[4096];
   gx_frame frames[2];
   wii_gpu gpu;
} gpu_fixture;

static gpu_fixture *
fixture_new(void)
{
   gpu_fixture *f = calloc(1, sizeof(*f));
   WII_CHECK(f != NULL);
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   wii_irq_init(&f->irq);
   WII_CHECK(wii_gpu_init(&f->gpu, &f->memory, &f->irq, f->capture, sizeof(f->capture),
                          f->frames));
   return f;
}

static void
fixture_free(gpu_fixture *f)
{
   free(f->mem1);
   free(f->mem2);
   free(f);
}

static void
pipe_u8(gpu_fixture *f, uint8_t value)
{
   uint32_t word = value;
   WII_CHECK(wii_gpu_mmio(&f->gpu, PIPE, 1, true, &word));
}

static void
pipe_u32(gpu_fixture *f, uint32_t value)
{
   WII_CHECK(wii_gpu_mmio(&f->gpu, PIPE, 4, true, &value));
}

static void
pipe_float(gpu_fixture *f, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   pipe_u32(f, bits);
}

static void
pipe_bp(gpu_fixture *f, uint32_t value)
{
   pipe_u8(f, 0x61);
   pipe_u32(f, value);
}

static void
pipe_cp(gpu_fixture *f, uint8_t command, uint32_t value)
{
   pipe_u8(f, 0x08);
   pipe_u8(f, command);
   pipe_u32(f, value);
}

static uint32_t
pe_read(gpu_fixture *f, uint32_t address)
{
   uint32_t value = 0xDEADu;
   WII_CHECK(wii_gpu_mmio(&f->gpu, address, 2, false, &value));
   return value;
}

static void
pe_write(gpu_fixture *f, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_gpu_mmio(&f->gpu, address, 2, true, &value));
}

/* Direct float XYZ + RGBA8 in VAT 0, plus an identity matrix and projection,
 * as libogc's setup leaves them. */
static void
pipe_setup(gpu_fixture *f)
{
   pipe_cp(f, 0x50, 0x00002200u);
   pipe_cp(f, 0x70, 0x00016009u);
   static const float identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
   pipe_u8(f, 0x10);
   pipe_u32(f, (11u << 16) | 0x0000u);
   for (unsigned i = 0; i < 12; i++) {
      pipe_float(f, identity[i]);
   }
   static const float ortho[6] = { 1, 0, 1, 0, -1, -1 };
   pipe_u8(f, 0x10);
   pipe_u32(f, (5u << 16) | 0x1020u);
   for (unsigned i = 0; i < 6; i++) {
      pipe_float(f, ortho[i]);
   }
   pipe_u8(f, 0x10);
   pipe_u32(f, 0x1026u);
   pipe_u32(f, 1u);
}

static void
pipe_triangle(gpu_fixture *f)
{
   pipe_u8(f, 0x90);
   pipe_u8(f, 0x00);
   pipe_u8(f, 0x03);
   for (unsigned i = 0; i < 3; i++) {
      pipe_float(f, (float) i * 0.25f);
      pipe_float(f, 0.5f);
      pipe_float(f, 0.0f);
      pipe_u32(f, 0xFF0000FFu);
   }
}

WII_TEST(gpu_draw_done_completes_frame_and_raises_pe_finish)
{
   gpu_fixture *f = fixture_new();
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F); /* GX_Init enables both */
   pipe_setup(f);
   pipe_triangle(f);
   WII_CHECK_U32(wii_gpu_service(&f->gpu), GX_FIFO_OK);
   WII_CHECK(wii_gpu_take_frame(&f->gpu) == NULL);
   WII_CHECK_U32(wii_gpu_pending_frame(&f->gpu)->draw_count, 1u);

   pipe_bp(f, 0x45000002u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(f->irq.flags & WII_GPU_PI_PE_FINISH);
   WII_CHECK_U32(pe_read(f, WII_PE_INTERRUPT_STATUS), 0x0Bu);

   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   WII_CHECK_U32(frame->draw_count, 1u);
   WII_CHECK_U32(frame->vertex_count, 3u);
   WII_CHECK_U32(frame->flags, 0u);
   WII_CHECK(frame->vertices[2].position[0] == 0.5f);
   WII_CHECK_U32(frame->vertices[0].color[0], 0xFFu);
   WII_CHECK(wii_gpu_take_frame(&f->gpu) == NULL);
   WII_CHECK(wii_gpu_last_frame(&f->gpu) == frame);
   WII_CHECK_U32(wii_gpu_pending_frame(&f->gpu)->draw_count, 0u);

   /* libogc's handler: status = (status & ~8) | 8. */
   pe_write(f, WII_PE_INTERRUPT_STATUS, (pe_read(f, WII_PE_INTERRUPT_STATUS) & ~8u) | 8u);
   WII_CHECK(!(f->irq.flags & WII_GPU_PI_PE_FINISH));
   WII_CHECK_U32(pe_read(f, WII_PE_INTERRUPT_STATUS), 0x03u);
   fixture_free(f);
}

WII_TEST(gpu_draw_sync_token_raises_pe_token)
{
   gpu_fixture *f = fixture_new();
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F);
   /* GX_SetDrawSync(0x1234): token with interrupt, then plain token. */
   pipe_bp(f, 0x48001234u);
   pipe_bp(f, 0x47001234u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(f->irq.flags & WII_GPU_PI_PE_TOKEN);
   WII_CHECK_U32(pe_read(f, WII_PE_TOKEN), 0x1234u);
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x07);
   WII_CHECK(!(f->irq.flags & WII_GPU_PI_PE_TOKEN));
   fixture_free(f);
}

WII_TEST(gpu_disabled_pe_interrupts_stay_pending_without_irq)
{
   gpu_fixture *f = fixture_new();
   pipe_bp(f, 0x45000002u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(!(f->irq.flags & WII_GPU_PI_PE_FINISH));
   WII_CHECK_U32(pe_read(f, WII_PE_INTERRUPT_STATUS), 0x08u);
   /* A boundary with no draws does not make an empty frame. */
   WII_CHECK(wii_gpu_take_frame(&f->gpu) == NULL);
   WII_CHECK_U32(f->gpu.frames_completed, 0u);
   fixture_free(f);
}

WII_TEST(gpu_copy_to_xfb_ends_frame_before_draw_done)
{
   gpu_fixture *f = fixture_new();
   pipe_setup(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u); /* GX_CopyDisp: copy to XFB */
   pipe_triangle(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52000000u); /* EFB to texture copy: not a boundary */
   pipe_bp(f, 0x45000002u);
   wii_gpu_service(&f->gpu);
   WII_CHECK_U32(f->gpu.frames_completed, 2u);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   /* The second frame's two triangles share a state: one draw. */
   WII_CHECK_U32(frame->draw_count, 1u);
   WII_CHECK_U32(frame->draws[0].count, 6u);
   fixture_free(f);
}

WII_TEST(gpu_follows_display_lists_and_indexed_matrices_in_guest_memory)
{
   gpu_fixture *f = fixture_new();
   pipe_setup(f);

   /* Position matrix 1 (row 3) comes from CP array 12 at MEM1 0x2000: it
    * scales x by 2. */
   static const float scale[12] = { 2, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
   for (unsigned i = 0; i < 12; i++) {
      uint32_t bits;
      memcpy(&bits, &scale[i], sizeof(bits));
      WII_CHECK(wii_mem_write(&f->memory, 0x80002000u + i * 4u, 4, bits));
   }
   pipe_cp(f, 0xAC, 0x00002000u); /* array 12 base (physical) */
   pipe_cp(f, 0xBC, 48u);         /* array 12 stride */
   pipe_u8(f, 0x20);              /* indexed XF A: index 0, 12 words to 0x000C */
   pipe_u32(f, (0u << 16) | (11u << 12) | 0x000Cu);
   pipe_cp(f, 0x30, 3u);          /* MATINDEX_A: position matrix row 3 */

   /* The triangle itself lives in a display list in MEM2. */
   uint8_t list[64];
   uint32_t n = 0;
   list[n++] = 0x90;
   list[n++] = 0x00;
   list[n++] = 0x03;
   for (unsigned i = 0; i < 3; i++) {
      const float xyz[3] = { 0.25f, (float) i * 0.1f, 0.0f };
      for (unsigned c = 0; c < 3; c++) {
         uint32_t bits;
         memcpy(&bits, &xyz[c], sizeof(bits));
         list[n++] = (uint8_t) (bits >> 24);
         list[n++] = (uint8_t) (bits >> 16);
         list[n++] = (uint8_t) (bits >> 8);
         list[n++] = (uint8_t) bits;
      }
      list[n++] = 0x10;
      list[n++] = 0x20;
      list[n++] = 0x30;
      list[n++] = 0xFF;
   }
   while (n % 32u) {
      list[n++] = 0x00; /* NOP padding, as GX_EndDispList leaves it */
   }
   WII_CHECK(wii_mem_write_bytes(&f->memory, 0x90000400u, list, n));
   pipe_u8(f, 0x40);
   pipe_u32(f, 0x10000400u);
   pipe_u32(f, n);
   /* A list outside RAM is skipped and counted. */
   pipe_u8(f, 0x40);
   pipe_u32(f, 0x0F000000u);
   pipe_u32(f, 32u);
   pipe_bp(f, 0x45000002u);

   WII_CHECK_U32(wii_gpu_service(&f->gpu), GX_FIFO_OK);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   WII_CHECK_U32(frame->draw_count, 1u);
   WII_CHECK(frame->vertices[0].position[0] == 0.5f);
   WII_CHECK_U32(frame->vertices[1].color[1], 0x20u);
   WII_CHECK_U32(f->gpu.counts.lists, 2u);
   WII_CHECK_U32(f->gpu.counts.indexed, 1u);
   WII_CHECK_U32(f->gpu.lists_missing, 1u);
   fixture_free(f);
}

WII_TEST(gpu_resolves_indexed_attributes_from_guest_arrays)
{
   gpu_fixture *f = fixture_new();
   pipe_setup(f);

   /* GX_SetArray(GX_VA_POS, MEM1 0x80003000, 12) with float xyz, and
    * GX_SetArray(GX_VA_CLR0, MEM2 0x90000800, 4) with RGBA8. */
   for (unsigned v = 0; v < 3; v++) {
      const float xyz[3] = { 0.125f * (float) v, -0.5f, 0.0f };
      for (unsigned c = 0; c < 3; c++) {
         uint32_t bits;
         memcpy(&bits, &xyz[c], sizeof(bits));
         WII_CHECK(wii_mem_write(&f->memory, 0x80003000u + v * 12u + c * 4u, 4, bits));
      }
      WII_CHECK(wii_mem_write(&f->memory, 0x90000800u + v * 4u, 4, 0x10203040u + v));
   }
   pipe_cp(f, 0xA0, 0x00003000u); /* position array base (physical) */
   pipe_cp(f, 0xB0, 12u);
   pipe_cp(f, 0xA2, 0x10000800u); /* colour 0 array base */
   pipe_cp(f, 0xB2, 4u);
   pipe_cp(f, 0x50, 0x00006400u); /* POS index8, CLR0 index16 */

   pipe_u8(f, 0x90);
   pipe_u8(f, 0x00);
   pipe_u8(f, 0x03);
   for (unsigned v = 0; v < 3; v++) {
      pipe_u8(f, (uint8_t) v);
      pipe_u8(f, 0x00);
      pipe_u8(f, (uint8_t) (2u - v));
   }
   /* An index past the end of MEM1 is dropped, not read. */
   pipe_cp(f, 0xA0, 0x000FFFF8u);
   pipe_u8(f, 0x98);
   pipe_u8(f, 0x00);
   pipe_u8(f, 0x01);
   pipe_u8(f, 0x00);
   pipe_u8(f, 0x00);
   pipe_u8(f, 0x00);
   pipe_bp(f, 0x45000002u);

   WII_CHECK_U32(wii_gpu_service(&f->gpu), GX_FIFO_OK);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   WII_CHECK_U32(frame->draw_count, 1u);
   WII_CHECK_U32(frame->vertex_count, 3u);
   WII_CHECK_U32(frame->dropped_draws, 1u);
   WII_CHECK(frame->vertices[2].position[0] == 0.25f);
   WII_CHECK(frame->vertices[1].position[1] == -0.5f);
   WII_CHECK_U32(frame->vertices[0].color[3], 0x42u); /* colour entry 2 */
   WII_CHECK_U32(frame->vertices[2].color[3], 0x40u); /* colour entry 0 */
   fixture_free(f);
}

WII_TEST(gpu_shadows_bp_texture_and_tev_state)
{
   gpu_fixture *f = fixture_new();
   /* GX_LoadTexObj for a 32x32 RGB5A3 texture at 0x80004000 in map 0, then
    * GX_SetNumTevStages(2) via GEN_MODE and a TEV order sampling map 0. */
   pipe_bp(f, 0x88000000u | 31u | (31u << 10) | (5u << 20));
   pipe_bp(f, 0x94000000u | (0x00004000u >> 5));
   pipe_bp(f, 0x00000410u);
   pipe_bp(f, 0x28000040u);
   wii_gpu_service(&f->gpu);

   gx_texture_map map;
   WII_CHECK(gx_bp_texture_map(&f->gpu.builder.bp, 0, &map));
   WII_CHECK_U32(map.address, 0x00004000u);
   WII_CHECK_U32(map.width, 32u);
   WII_CHECK_U32(map.format, 5u);
   gx_gen_mode mode;
   WII_CHECK(gx_bp_gen_mode(&f->gpu.builder.bp, &mode));
   WII_CHECK_U32(mode.tev_stages, 2u);
   WII_CHECK_U32(mode.color_channels, 1u);
   gx_tev_stage stage;
   WII_CHECK(gx_bp_tev_stage(&f->gpu.builder.bp, 0, &stage));
   WII_CHECK(stage.texture_enabled);
   fixture_free(f);
}
