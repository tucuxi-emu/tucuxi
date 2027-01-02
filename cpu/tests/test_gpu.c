/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "wii/cpu.h"
#include "wii/gpu.h"
#include "wii/recomp_mem.h"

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
   /* One colour channel, the vertex's own colour. */
   static const uint16_t channel[3] = { 0x1009, 0x100E, 0x1010 };
   for (unsigned i = 0; i < 3; i++) {
      pipe_u8(f, 0x10);
      pipe_u32(f, channel[i]);
      pipe_u32(f, 1u);
   }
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

WII_TEST(gpu_draw_done_raises_pe_finish_and_the_copy_completes_the_frame)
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
   WII_CHECK_U32(pe_read(f, WII_PE_INTERRUPT_STATUS), 0x03u);
   /* The picture is not finished: a guest may wait after every draw. */
   WII_CHECK(wii_gpu_take_frame(&f->gpu) == NULL);
   WII_CHECK_U32(wii_gpu_pending_frame(&f->gpu)->draw_count, 1u);

   pipe_bp(f, 0x52004000u); /* GX_CopyDisp */
   wii_gpu_service(&f->gpu);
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

/* GX_CopyDisp of 640x480 to an XFB, clearing the EFB. */
static void
pipe_copy_display(gpu_fixture *f, uint32_t address)
{
   pipe_bp(f, 0x49000000u);
   pipe_bp(f, 0x4A000000u | (479u << 10) | 639u);
   pipe_bp(f, 0x4B000000u | (address >> 5));
   pipe_bp(f, 0x4D000000u | (1280u >> 5));
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
}

/* A picture GX draws is never in guest memory. While the program loads its
 * next one, the host must not show the empty memory instead. */
WII_TEST(gpu_owns_an_xfb_until_the_program_writes_to_it)
{
   gpu_fixture *f = fixture_new();
   const uint32_t xfb = 0x40000u;
   WII_CHECK(!wii_gpu_owns_xfb(&f->gpu, xfb));
   pipe_setup(f);
   pipe_triangle(f);
   pipe_copy_display(f, xfb);
   WII_CHECK(wii_gpu_owns_xfb(&f->gpu, 0x80000000u | xfb));
   WII_CHECK(wii_gpu_owns_xfb(&f->gpu, xfb + 1280u)); /* the bottom field */
   WII_CHECK(!wii_gpu_owns_xfb(&f->gpu, xfb - 1280u));
   WII_CHECK(!wii_gpu_owns_xfb(&f->gpu, xfb + 480u * 1280u));

   /* A console prints one 8x16 character over it. */
   for (unsigned line = 0; line < 16; line++) {
      memset(f->mem1 + xfb + (100u + line) * 1280u + 64u, 0xEB, 16);
   }
   WII_CHECK(!wii_gpu_owns_xfb(&f->gpu, xfb));

   /* The next picture covers it; an empty screen after that does not. */
   pipe_triangle(f);
   pipe_copy_display(f, xfb);
   WII_CHECK(wii_gpu_owns_xfb(&f->gpu, xfb));
   pipe_copy_display(f, xfb);
   WII_CHECK(!wii_gpu_owns_xfb(&f->gpu, xfb));
   fixture_free(f);
}

WII_TEST(gpu_exchanges_a_taken_frame_for_an_empty_one)
{
   gpu_fixture *f = fixture_new();
   gx_frame *spare = calloc(1, sizeof(*spare));
   WII_CHECK(spare != NULL);
   spare->draw_count = 3; /* left from an earlier picture */
   pipe_setup(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_service(&f->gpu);
   const gx_frame *taken = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(taken != NULL);
   gx_frame *kept = wii_gpu_exchange_frame(&f->gpu, spare);
   WII_CHECK(kept == taken);

   /* Two more pictures leave the kept one alone, and use the spare. */
   pipe_triangle(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_service(&f->gpu);
   WII_CHECK_U32(kept->vertex_count, 3u);
   WII_CHECK_U32(wii_gpu_take_frame(&f->gpu)->vertex_count, 6u);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(wii_gpu_take_frame(&f->gpu) == spare);
   WII_CHECK_U32(spare->draw_count, 1u);
   WII_CHECK_U32(spare->vertex_count, 3u);
   WII_CHECK_U32(kept->vertex_count, 3u);
   free(spare);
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

/* The acknowledge bits are write only. If they could be read, libogc's token
 * handler, status = (status & ~4) | 4, would acknowledge a finish as well and
 * GX_DrawDone would wait for ever. */
WII_TEST(gpu_acknowledging_a_token_keeps_a_finish)
{
   gpu_fixture *f = fixture_new();
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F);
   pipe_bp(f, 0x48001234u);
   pipe_bp(f, 0x45000002u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(f->irq.flags & WII_GPU_PI_PE_TOKEN);
   pe_write(f, WII_PE_INTERRUPT_STATUS, (pe_read(f, WII_PE_INTERRUPT_STATUS) & ~4u) | 4u);
   WII_CHECK(!(f->irq.flags & WII_GPU_PI_PE_TOKEN));
   WII_CHECK(f->irq.flags & WII_GPU_PI_PE_FINISH);
   pe_write(f, WII_PE_INTERRUPT_STATUS, (pe_read(f, WII_PE_INTERRUPT_STATUS) & ~8u) | 8u);
   WII_CHECK(!(f->irq.flags & WII_GPU_PI_PE_FINISH));
   fixture_free(f);
}

WII_TEST(gpu_disabled_pe_interrupts_stay_pending_without_irq)
{
   gpu_fixture *f = fixture_new();
   pipe_bp(f, 0x45000002u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(!(f->irq.flags & WII_GPU_PI_PE_FINISH));
   WII_CHECK_U32(pe_read(f, WII_PE_INTERRUPT_STATUS), 0u);
   /* Enabling it lets the waiting one through. */
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x02);
   WII_CHECK(f->irq.flags & WII_GPU_PI_PE_FINISH);
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x00);
   WII_CHECK(!(f->irq.flags & WII_GPU_PI_PE_FINISH));
   /* A boundary with no draws does not make an empty frame. */
   WII_CHECK(wii_gpu_take_frame(&f->gpu) == NULL);
   WII_CHECK_U32(f->gpu.frames_completed, 0u);
   fixture_free(f);
}

/* GRRLIB copies an off-screen picture to the XFB to clear the EFB, and the
 * real one over it before the retrace. */
WII_TEST(gpu_shows_the_last_frame_before_a_retrace)
{
   gpu_fixture *f = fixture_new();
   pipe_setup(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_service(&f->gpu);
   wii_gpu_retrace(&f->gpu, 0); /* no retrace yet */
   WII_CHECK(wii_gpu_take_shown_frame(&f->gpu, true) == NULL);

   pipe_triangle(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(wii_gpu_take_shown_frame(&f->gpu, true) == NULL);
   wii_gpu_retrace(&f->gpu, 1);
   const gx_frame *frame = wii_gpu_take_shown_frame(&f->gpu, true);
   WII_CHECK(frame != NULL);
   WII_CHECK_U32(frame ? frame->vertex_count : 0u, 6u);
   WII_CHECK(wii_gpu_take_shown_frame(&f->gpu, true) == NULL);

   /* A frame after the retrace waits for the next one. */
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_service(&f->gpu);
   wii_gpu_retrace(&f->gpu, 1);
   WII_CHECK(wii_gpu_take_shown_frame(&f->gpu, true) == NULL);
   /* Without retraces it would wait for ever. */
   WII_CHECK(wii_gpu_take_shown_frame(&f->gpu, false) != NULL);
   fixture_free(f);
}

WII_TEST(gpu_only_a_copy_to_xfb_ends_a_frame)
{
   gpu_fixture *f = fixture_new();
   pipe_setup(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u); /* GX_CopyDisp: copy to XFB */
   pipe_triangle(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52000000u); /* EFB to texture copy: not a boundary */
   pipe_bp(f, 0x45000002u); /* nor is draw done */
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_service(&f->gpu);
   WII_CHECK_U32(f->gpu.frames_completed, 2u);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   /* The texture copy keeps the third triangle apart from the first two. */
   WII_CHECK_U32(frame->draw_count, 2u);
   WII_CHECK_U32(frame->draws[0].count, 6u);
   WII_CHECK_U32(frame->draws[1].count, 3u);
   fixture_free(f);
}

/* Programs copy a drawn picture to a texture once and use it from then on, so
 * the frame that made it must reach the renderer even if nobody took it in
 * time. */
WII_TEST(gpu_keeps_an_untaken_frame_that_copies_to_a_texture)
{
   gpu_fixture *f = fixture_new();
   pipe_setup(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52000060u); /* to an RGBA8 texture */
   pipe_bp(f, 0x52004800u); /* to the XFB, clear */
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
   WII_CHECK_U32(f->gpu.frames_completed, 3u);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   WII_CHECK_U32(frame->draw_count, 3u);
   WII_CHECK_U32(frame->shown_first, 2u);
   WII_CHECK_U32(frame->copy_count, 4u);
   WII_CHECK(!frame->copies[0].to_xfb);
   WII_CHECK_U32(frame->copies[0].draw_index, 1u);
   /* Once taken, frames are separate again, and untaken ones are dropped. */
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
   frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   WII_CHECK_U32(frame->draw_count, 1u);
   WII_CHECK_U32(frame->shown_first, 0u);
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
   pipe_bp(f, 0x52004000u);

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

static uint32_t
fifo_read(gpu_fixture *f, uint32_t address)
{
   uint32_t value = 0xDEADu;
   WII_CHECK(wii_gpu_mmio(&f->gpu, address, 4, false, &value));
   return value;
}

static void
fifo_write(gpu_fixture *f, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_gpu_mmio(&f->gpu, address, 4, true, &value));
}

/* A CP register pair: low half first. */
static void
cp_write(gpu_fixture *f, uint32_t offset, uint32_t value)
{
   pe_write(f, 0xCC000000u + offset, value & 0xFFFFu);
   pe_write(f, 0xCC000002u + offset, value >> 16);
}

/* Give the pipe the buffer at physical address @p base. */
static void
pi_fifo(gpu_fixture *f, uint32_t base, uint32_t size)
{
   fifo_write(f, 0xCC00300Cu, base);
   fifo_write(f, 0xCC003010u, base + size - 4u);
   fifo_write(f, 0xCC003014u, base);
}

WII_TEST(gpu_records_a_display_list_while_the_pipe_is_unlinked)
{
   for (unsigned direct = 0; direct < 2; direct++) {
      gpu_fixture *f = fixture_new();
      if (direct) {
         wii_gpu_attach_pipe(&f->gpu);
      }
      /* The main FIFO, linked: its bytes are drawn. */
      pi_fifo(f, 0x40000, 0x10000);
      pe_write(f, 0xCC000002u, 0x11u);
      pipe_setup(f);

      pe_write(f, 0xCC000002u, 0x01u);
      pi_fifo(f, 0x2000, 0x1000);
      for (unsigned i = 0; i < 40; i++) {
         /* 5 bytes each: a register load of the viewport's kind. */
         if (direct) {
            WII_CHECK(wii_mem_write(&f->memory, PIPE, 1, 0x61));
            WII_CHECK(wii_mem_write(&f->memory, PIPE, 4, 0x59000000u + i));
         } else {
            pipe_bp(f, 0x59000000u + i);
         }
      }
      /* 200 bytes: 6 bursts of 32 are out, 8 bytes wait in the pipe. */
      WII_CHECK_U32(fifo_read(f, 0xCC003014u), 0x20C0u);
      for (unsigned i = 0; i < 8; i++) {
         pipe_u32(f, 0);
      }
      WII_CHECK_U32(fifo_read(f, 0xCC003014u), 0x20E0u);
      const uint32_t before = f->gpu.counts.bp;
      WII_CHECK(wii_gpu_service(&f->gpu) == GX_FIFO_OK);
      WII_CHECK_U32(f->gpu.counts.bp, before); /* recorded, not executed */
      WII_CHECK(f->mem1[0x2000] == 0x61 && f->mem1[0x2001] == 0x59);
      WII_CHECK(f->mem1[0x2000 + 195] == 0x61 && f->mem1[0x2000 + 199] == 39);
      WII_CHECK(f->mem1[0x20E0] == 0);

      /* Linked again: the list is called like any other. */
      pi_fifo(f, 0x40000, 0x10000);
      pe_write(f, 0xCC000002u, 0x11u);
      pipe_u8(f, 0x40);
      pipe_u32(f, 0x2000);
      pipe_u32(f, 0xE0);
      WII_CHECK(wii_gpu_service(&f->gpu) == GX_FIFO_OK);
      WII_CHECK_U32(f->gpu.counts.bp, before + 40u);
      WII_CHECK_U32(f->gpu.builder.bp.regs[0x59], 39u);
      WII_CHECK_U32(wii_gpu_lost_bytes(&f->gpu), 0);
      WII_CHECK_U32(f->gpu.counts.unknown, 0);
      fixture_free(f);
   }
}

WII_TEST(gpu_reads_a_fifo_recorded_before_it_was_given)
{
   gpu_fixture *f = fixture_new();

   /* A buffer of four bursts whose write pointer starts at the third. */
   pi_fifo(f, 0x3000, 0x80);
   fifo_write(f, 0xCC003014u, 0x3040u);
   WII_CHECK_U32(fifo_read(f, 0xCC003014u), 0x3040u);
   for (unsigned i = 0; i < 16; i++) {
      pipe_bp(f, 0x59000000u + i);
   }
   for (unsigned i = 0; i < 4; i++) {
      pipe_u32(f, 0);
   }
   /* 96 bytes: past the end and into the first burst, which it reports. */
   WII_CHECK_U32(fifo_read(f, 0xCC003014u), 0x20003020u);
   WII_CHECK(wii_gpu_service(&f->gpu) == GX_FIFO_OK);
   WII_CHECK_U32(f->gpu.counts.bp, 0);

   cp_write(f, 0x20, 0x3000);
   cp_write(f, 0x24, 0x307C);
   cp_write(f, 0x30, 96);
   cp_write(f, 0x34, 0x3020);
   cp_write(f, 0x38, 0x3040);
   pe_write(f, 0xCC000002u, 0x01u);
   WII_CHECK(wii_gpu_service(&f->gpu) == GX_FIFO_OK);
   WII_CHECK_U32(f->gpu.counts.bp, 16);
   WII_CHECK_U32(f->gpu.builder.bp.regs[0x59], 15u);
   /* It has read everything, once. */
   WII_CHECK_U32(pe_read(f, 0xCC000030u), 0);
   WII_CHECK_U32(pe_read(f, 0xCC000038u), 0x3020u);
   pe_write(f, 0xCC000002u, 0x11u);
   WII_CHECK(wii_gpu_service(&f->gpu) == GX_FIFO_OK);
   WII_CHECK_U32(f->gpu.counts.bp, 16);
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
   pipe_bp(f, 0x52004000u);

   WII_CHECK_U32(wii_gpu_service(&f->gpu), GX_FIFO_OK);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   WII_CHECK(frame != NULL);
   WII_CHECK_U32(frame->draw_count, 1u);
   WII_CHECK_U32(frame->vertex_count, 3u);
   WII_CHECK_U32(frame->dropped_draws, 1u);
   WII_CHECK_U32(f->gpu.dropped_draws, 1u);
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

/*
 * The direct pipe path against the MMIO one it replaces. Two devices take the
 * same guest writes; one has only the MMIO hook, the other only the direct
 * path (no hook, so a write the path misses faults). Their captures must match.
 */
typedef struct pipe_pair
{
   gpu_fixture *mmio;
   gpu_fixture *direct;
} pipe_pair;

static pipe_pair
pipe_pair_new(uint32_t capacity)
{
   pipe_pair pair = { fixture_new(), fixture_new() };
   pair.mmio->memory.mmio = wii_gpu_mmio;
   pair.mmio->memory.mmio_ctx = &pair.mmio->gpu;
   wii_gpu_attach_pipe(&pair.direct->gpu);
   WII_CHECK(gx_fifo_capture_init(&pair.mmio->gpu.capture, pair.mmio->capture, capacity));
   WII_CHECK(gx_fifo_capture_init(&pair.direct->gpu.capture, pair.direct->capture, capacity));
   return pair;
}

static void
pipe_pair_check(const pipe_pair *pair)
{
   const gx_fifo_capture *a = &pair->mmio->gpu.capture;
   const gx_fifo_capture *b = &pair->direct->gpu.capture;
   WII_CHECK_U32(b->length, a->length);
   WII_CHECK_U32(b->write_count, a->write_count);
   WII_CHECK_U32(b->lost_bytes, a->lost_bytes);
   WII_CHECK_U32(b->pipe_slot_mask, a->pipe_slot_mask);
   WII_CHECK(memcmp(pair->direct->capture, pair->mmio->capture,
                    sizeof(pair->mmio->capture)) == 0);
}

static void
pipe_pair_free(pipe_pair *pair)
{
   fixture_free(pair->mmio);
   fixture_free(pair->direct);
}

static void
pipe_cpu_init(wii_cpu *cpu, gpu_fixture *f)
{
   wii_cpu_init(cpu, &f->memory, 0x80003100u);
   for (unsigned i = 1; i < 32; i++) {
      cpu->gpr[i] = 0x01020304u * i + 0x80u;
   }
   cpu->gpr[10] = PIPE;
   cpu->fpr[1] = 1.0 / 3.0;
   cpu->ps1[1] = -2.5e7;
}

/* Every store form, as the interpreter runs it (also inside blocks, through
 * wii_recomp_execute, which is how psq_st runs there). */
static void
run_pipe_stores(wii_cpu *cpu)
{
   static const uint32_t program[] = {
      0x986A0000u, /* stb r3, 0(r10) */
      0xB08A0000u, /* sth r4, 0(r10) */
      0x90AA0000u, /* stw r5, 0(r10) */
      0x98CA0005u, /* stb r6, 5(r10) */
      0xB0EA003Eu, /* sth r7, 0x3E(r10) */
      0x910A003Du, /* stw r8, 0x3D(r10) (runs past the pipe's last word) */
      0xD02A0000u, /* stfs f1, 0(r10) */
      0xD82A0008u, /* stfd f1, 8(r10) */
      0xBFAA0010u, /* stmw r29, 16(r10) */
      0xF02A0000u, /* psq_st f1, 0(r10), 0, 0 (two floats) */
      0xF02A1000u, /* psq_st f1, 0(r10), 0, 1 (two bytes) */
      0xF02AA000u, /* psq_st f1, 0(r10), 1, 2 (one halfword) */
   };

   cpu->spr_high[1] = 0x0004u; /* GQR1: store U8 */
   cpu->spr_high[2] = 0x0007u; /* GQR2: store S16 */
   for (size_t i = 0; i < WII_ARRAY_SIZE(program); i++) {
      WII_CHECK(wii_recomp_execute(cpu, 0x80003100u + (uint32_t) i * 4u, program[i]));
   }
}

/* The helpers a block's stores call. */
static void
run_pipe_helpers(wii_cpu *cpu)
{
   WII_CHECK(wii_recomp_store(cpu, PIPE, 1, 0x11223344u));
   WII_CHECK(wii_recomp_store(cpu, PIPE + 2u, 2, 0x55667788u));
   WII_CHECK(wii_recomp_store(cpu, PIPE + 0x3Cu, 4, 0x99AABBCCu));
   WII_CHECK(wii_recomp_fp(cpu, PIPE, 4, 1));      /* stfs */
   WII_CHECK(wii_recomp_fp(cpu, PIPE + 8u, 6, 1)); /* stfd */
}

WII_TEST(pipe_direct_path_captures_what_mmio_captures)
{
   pipe_pair pair = pipe_pair_new(4096);
   wii_cpu a;
   wii_cpu b;

   pipe_cpu_init(&a, pair.mmio);
   pipe_cpu_init(&b, pair.direct);
   run_pipe_stores(&a);
   run_pipe_stores(&b);
   run_pipe_helpers(&a);
   run_pipe_helpers(&b);
   pipe_pair_check(&pair);
   /* stb sth stw stb sth stw stfs stfd stmw psq_st*3, then the helpers. */
   WII_CHECK_U32(pair.direct->gpu.capture.length,
                 1 + 2 + 4 + 1 + 2 + 4 + 4 + 8 + 12 + 8 + 2 + 2 + 1 + 2 + 4 + 4 + 8);
   WII_CHECK_U32(pair.direct->gpu.capture.lost_bytes, 0);
   pipe_pair_free(&pair);
}

/* A full buffer drops a write whole, and a shorter one after it can fit. */
WII_TEST(pipe_direct_path_counts_overflow_as_mmio_does)
{
   for (uint32_t capacity = 0; capacity <= 72; capacity++) {
      pipe_pair pair = pipe_pair_new(capacity);
      wii_cpu a;
      wii_cpu b;

      pipe_cpu_init(&a, pair.mmio);
      pipe_cpu_init(&b, pair.direct);
      run_pipe_stores(&a);
      run_pipe_stores(&b);
      run_pipe_helpers(&a);
      run_pipe_helpers(&b);
      pipe_pair_check(&pair);
      WII_CHECK((pair.direct->gpu.capture.lost_bytes == 0) == (capacity >= 69));
      pipe_pair_free(&pair);
   }
}

/* The path follows the owner when it drains, resets or swaps the buffer. */
WII_TEST(pipe_direct_path_reads_the_capture_on_every_write)
{
   pipe_pair pair = pipe_pair_new(4096);
   uint8_t other[8] = { 0 };

   WII_CHECK(wii_mem_write(&pair.direct->memory, PIPE, 4, 0x01020304u));
   gx_fifo_capture_reset(&pair.direct->gpu.capture);
   pair.direct->gpu.capture.bytes = other;
   pair.direct->gpu.capture.capacity = 4;
   WII_CHECK(wii_mem_write(&pair.direct->memory, PIPE, 4, 0xA1B2C3D4u));
   WII_CHECK(wii_mem_write(&pair.direct->memory, PIPE, 1, 0xEEu));
   WII_CHECK_U32(other[0], 0xA1u);
   WII_CHECK_U32(other[3], 0xD4u);
   WII_CHECK_U32(pair.direct->gpu.capture.length, 4);
   WII_CHECK_U32(pair.direct->gpu.capture.lost_bytes, 1);
   pipe_pair_free(&pair);
}

/* Only the pipe's own addresses take the path, and only once it is attached:
 * neighbours and other windows onto the same register fault as before. */
WII_TEST(pipe_direct_path_takes_only_the_pipe)
{
   static const uint32_t others[] = {
      PIPE - 4u, PIPE + 0x40u, 0x0C008000u, 0x8C008000u, 0xCD008000u, 0xEC008000u,
   };
   pipe_pair pair = pipe_pair_new(4096);

   for (size_t i = 0; i < WII_ARRAY_SIZE(others); i++) {
      WII_CHECK(!wii_mem_write(&pair.direct->memory, others[i], 4, 1));
      WII_CHECK(!wii_mem_write(&pair.mmio->memory, others[i], 4, 1));
   }
   uint32_t value = 0;
   WII_CHECK(!wii_mem_read(&pair.direct->memory, PIPE, 4, &value));
   WII_CHECK(!wii_mem_write(&pair.direct->memory, PIPE, 3, 1));
   pipe_pair_check(&pair);
   WII_CHECK_U32(pair.direct->gpu.capture.pipe_slot_mask, 0);

   pair.direct->memory.pipe = NULL;
   WII_CHECK(!wii_mem_write(&pair.direct->memory, PIPE, 4, 1));
   pipe_pair_free(&pair);
}

static uint64_t s_log_time;

static uint64_t
log_clock(void)
{
   return ++s_log_time;
}

typedef struct log_fixture
{
   gx_command_log logs[2];
   uint8_t bytes[2][4096];
   gx_command_time times[2][8];
} log_fixture;

static void
log_setup(gpu_fixture *f, log_fixture *l)
{
   for (unsigned i = 0; i < 2; i++) {
      gx_command_log_init(&l->logs[i], l->bytes[i], sizeof(l->bytes[i]), l->times[i], 8);
   }
   wii_gpu_set_logs(&f->gpu, l->logs, log_clock);
}

WII_TEST(gpu_logs_the_next_whole_frame)
{
   static log_fixture l;
   gpu_fixture *f = fixture_new();
   log_setup(f, &l);
   pipe_setup(f);
   pipe_triangle(f);
   wii_gpu_service(&f->gpu);
   wii_gpu_want_log(&f->gpu);
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
   /* It was asked for in the middle of this one. */
   WII_CHECK(wii_gpu_take_frame(&f->gpu) != NULL);
   WII_CHECK(wii_gpu_take_log(&f->gpu) == NULL);

   pipe_bp(f, 0x41000018u);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   pipe_triangle(f); /* the frame after it is not part of it */
   wii_gpu_service(&f->gpu);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   const gx_command_log *log = wii_gpu_take_log(&f->gpu);
   WII_CHECK(frame != NULL && log != NULL);
   const uint8_t *b = log->bytes;
   WII_CHECK_U32(log->length, 5u + 3u + 3u * 16u + 5u);
   WII_CHECK(memcmp(b, "\x61\x41\x00\x00\x18\x90\x00\x03", 8) == 0);
   WII_CHECK(memcmp(b + 56, "\x61\x52\x00\x48\x00", 5) == 0);
   WII_CHECK_U32(log->lost, 0u);
   WII_CHECK_U32(log->time_count, 1u);
   WII_CHECK_U32(log->times[0].offset, 5u);
   WII_CHECK_U32(log->times[0].what, 0u);
   WII_CHECK_U32(log->times[0].size, 3u);
   WII_CHECK_U32(log->times[0].ticks, 1u);
   WII_CHECK_U32(log->cp.vcd_lo, 0x2200u);
   WII_CHECK(log->ended > log->started);
   /* It ended there: what follows changes nothing. */
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
   WII_CHECK_U32(log->length, 61u);
   WII_CHECK(wii_gpu_take_log(&f->gpu) == NULL);
   fixture_free(f);
}

WII_TEST(gpu_log_follows_frames_that_are_joined_or_replaced)
{
   static log_fixture l;
   gpu_fixture *f = fixture_new();
   log_setup(f, &l);
   pipe_setup(f);
   wii_gpu_want_log(&f->gpu);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
   wii_gpu_take_frame(&f->gpu);
   /* Replaced before anybody took it. */
   pipe_triangle(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   /* Kept for its copy to a texture, then joined. */
   pipe_triangle(f);
   pipe_bp(f, 0x52000060u);
   pipe_bp(f, 0x52004800u);
   pipe_bp(f, 0x41000018u);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
   const gx_frame *frame = wii_gpu_take_frame(&f->gpu);
   const gx_command_log *log = wii_gpu_take_log(&f->gpu);
   WII_CHECK(frame != NULL && log != NULL);
   WII_CHECK_U32(frame->draw_count, 2u);
   WII_CHECK_U32(log->length, 51u + 5u + 5u + 5u + 51u + 5u);
   WII_CHECK_U32(log->time_count, 2u);
   WII_CHECK_U32(log->times[1].offset, 66u);
   WII_CHECK_U32(log->times[1].what, 1u);
   WII_CHECK(log->bytes[log->times[1].offset] == 0x90u);
   fixture_free(f);
}

WII_TEST(gpu_log_needs_no_guest_memory)
{
   static log_fixture l;
   gpu_fixture *f = fixture_new();
   log_setup(f, &l);
   pipe_setup(f);
   wii_gpu_want_log(&f->gpu);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   /* An indexed matrix load, and a list that sets a register. */
   WII_CHECK(wii_mem_write(&f->memory, 0x80002000u, 4, 0x40000000u));
   pipe_cp(f, 0xAC, 0x00002000u);
   pipe_u8(f, 0x20);
   pipe_u32(f, 0x0000000Cu); /* one word, to 0x000C */
   static const uint8_t list[32] = { 0x61, 0x41, 0x00, 0x00, 0x18 };
   WII_CHECK(wii_mem_write_bytes(&f->memory, 0x90000400u, list, sizeof(list)));
   pipe_u8(f, 0x40);
   pipe_u32(f, 0x10000400u);
   pipe_u32(f, 32u);
   pipe_triangle(f);
   pipe_bp(f, 0x52004800u);
   wii_gpu_service(&f->gpu);
   WII_CHECK(wii_gpu_take_frame(&f->gpu) != NULL);
   const gx_command_log *log = wii_gpu_take_log(&f->gpu);
   WII_CHECK(log != NULL);
   WII_CHECK(memcmp(log->bytes, "\x08\xAC\x00\x00\x20\x00"
                                "\x10\x00\x00\x00\x0C\x40\x00\x00\x00"
                                "\x61\x41\x00\x00\x18\x90", 21) == 0);
   WII_CHECK_U32(log->time_count, 2u);
   WII_CHECK_U32(log->times[0].kind, GX_COMMAND_LIST);
   WII_CHECK_U32(log->times[0].offset, 15u);
   WII_CHECK_U32(log->times[0].what, 0x10000400u);
   WII_CHECK_U32(log->times[0].size, 32u);
   fixture_free(f);
}
