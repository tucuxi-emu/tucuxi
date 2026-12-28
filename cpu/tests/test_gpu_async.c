/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The GX device with its decoder on another thread (ADR 0016): first with
 * the worker stepped by hand, then on a real one. */
#include "test.h"

#include <sched.h>
#include <stdlib.h>
#include <string.h>

#include "gx_thread.h"
#include "wii/gpu.h"

#define PIPE 0xCC008000u
/* Guest memory the vertex array lives in. */
#define ARRAY 0x00002000u

typedef struct async_fixture
{
   uint8_t *mem1;
   uint8_t *mem2;
   wii_memory memory;
   wii_irq irq;
   uint8_t capture[8192];
   gx_frame frames[2];
   wii_gpu gpu;
   /* For the hand-stepped worker. */
   uint8_t ring[64];
   uint8_t staging[512];
   unsigned wakes;
   unsigned waits;
   gx_thread thread;
} async_fixture;

static async_fixture *
fixture_new(void)
{
   async_fixture *f = calloc(1, sizeof(*f));
   f->mem1 = calloc(1, 0x100000);
   f->mem2 = calloc(1, 0x100000);
   WII_CHECK(wii_memory_init(&f->memory, f->mem1, 0x100000, f->mem2, 0x100000));
   wii_irq_init(&f->irq);
   WII_CHECK(wii_gpu_init(&f->gpu, &f->memory, &f->irq, f->capture, sizeof(f->capture),
                          f->frames));
   return f;
}

static void
fixture_free(async_fixture *f)
{
   free(f->mem1);
   free(f->mem2);
   free(f);
}

static void
step_wake(void *user)
{
   ((async_fixture *) user)->wakes++;
}

/* The worker runs only when the guest's side waits for it. */
static void
step_wait(void *user)
{
   async_fixture *f = user;
   f->waits++;
   WII_CHECK(wii_gpu_worker_step(&f->gpu));
}

static void
attach_stepped(async_fixture *f)
{
   const wii_gpu_worker_hooks hooks = { step_wake, step_wait, f };
   WII_CHECK(wii_gpu_worker_attach(&f->gpu, f->ring, sizeof(f->ring), f->staging,
                                   sizeof(f->staging), &hooks));
}

static void
pipe_write(async_fixture *f, uint32_t value, unsigned size)
{
   WII_CHECK(wii_gpu_mmio(&f->gpu, PIPE, size, true, &value));
}

static void
pipe_bp(async_fixture *f, uint32_t value)
{
   pipe_write(f, 0x61, 1);
   pipe_write(f, value, 4);
}

static void
pipe_cp(async_fixture *f, uint8_t command, uint32_t value)
{
   pipe_write(f, 0x08, 1);
   pipe_write(f, command, 1);
   pipe_write(f, value, 4);
}

static void
pipe_float(async_fixture *f, float value)
{
   uint32_t bits;
   memcpy(&bits, &value, sizeof(bits));
   pipe_write(f, bits, 4);
}

static uint32_t
pe_read(async_fixture *f, uint32_t address)
{
   uint32_t value = 0xDEADu;
   WII_CHECK(wii_gpu_mmio(&f->gpu, address, 2, false, &value));
   return value;
}

static void
pe_write(async_fixture *f, uint32_t address, uint32_t value)
{
   WII_CHECK(wii_gpu_mmio(&f->gpu, address, 2, true, &value));
}

/* Indexed f32 XYZ positions from ARRAY, identity model view, an orthographic
 * projection that passes x through. */
static void
pipe_setup(async_fixture *f)
{
   static const float identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
   static const float ortho[6] = { 1, 0, 1, 0, -1, -1 };

   pipe_cp(f, 0x50, 2u << 9);
   pipe_cp(f, 0x70, 1u | (4u << 1));
   pipe_cp(f, 0xA0, ARRAY);
   pipe_cp(f, 0xB0, 12);
   pipe_write(f, 0x10, 1);
   pipe_write(f, 11u << 16, 4);
   for (unsigned i = 0; i < 12; i++) {
      pipe_float(f, identity[i]);
   }
   pipe_write(f, 0x10, 1);
   pipe_write(f, (5u << 16) | 0x1020u, 4);
   for (unsigned i = 0; i < 6; i++) {
      pipe_float(f, ortho[i]);
   }
   pipe_write(f, 0x10, 1);
   pipe_write(f, 0x1026u, 4);
   pipe_write(f, 1u, 4);
}

static void
pipe_triangle(async_fixture *f)
{
   pipe_write(f, 0x90, 1);
   pipe_write(f, 3, 2);
   for (unsigned i = 0; i < 3; i++) {
      pipe_write(f, i, 1);
   }
}

/* The guest rewrites its vertex array: x = @p value, y = 0 to 2, so that the
 * triangle is not a single point, which would be left out. */
static void
write_array(async_fixture *f, float value)
{
   for (unsigned i = 0; i < 3; i++) {
      const float place[2] = { value, (float) i };
      for (unsigned c = 0; c < 2; c++) {
         uint32_t bits;
         memcpy(&bits, &place[c], sizeof(bits));
         WII_CHECK(wii_mem_write(&f->memory, 0x80000000u + ARRAY + i * 12u + c * 4u, 4, bits));
      }
   }
}

WII_TEST(gpu_worker_events_reach_the_guest_only_through_its_service)
{
   async_fixture *f = fixture_new();
   attach_stepped(f);
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F);
   pipe_bp(f, 0x48001234u); /* token with interrupt */
   pipe_bp(f, 0x45000002u); /* draw done */
   for (unsigned i = 0; i < WII_GPU_HANDOFF_TICKS; i++) {
      wii_gpu_service(&f->gpu);
   }
   WII_CHECK_U32(f->gpu.capture.length, 0u);
   WII_CHECK(f->wakes != 0);
   while (wii_gpu_worker_step(&f->gpu)) {
   }
   /* Decoded, but the worker touched neither interrupts nor registers. */
   WII_CHECK_U32(f->irq.flags, 0u);
   WII_CHECK_U32(f->gpu.pe_pending, 0u);
   WII_CHECK_U32(f->gpu.pe_token, 0u);

   wii_gpu_service(&f->gpu);
   WII_CHECK_U32(f->irq.flags, WII_GPU_PI_PE_TOKEN | WII_GPU_PI_PE_FINISH);
   WII_CHECK_U32(f->gpu.pe_token, 0x1234u);
   /* Acknowledged, and not raised a second time. */
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F);
   wii_gpu_service(&f->gpu);
   WII_CHECK_U32(f->irq.flags, 0u);
   wii_gpu_worker_detach(&f->gpu);
   fixture_free(f);
}

/* The VM tick skips the service when it is not due. */
WII_TEST(gpu_worker_events_make_a_service_due_without_captured_bytes)
{
   async_fixture *f = fixture_new();
   WII_CHECK(!wii_gpu_service_due(&f->gpu));
   attach_stepped(f);
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F);
   const uint32_t events[] = { 0x45000002u, 0x48001234u }; /* finish, token */
   for (unsigned e = 0; e < 2; e++) {
      pipe_bp(f, events[e]);
      WII_CHECK(wii_gpu_service_due(&f->gpu));
      for (unsigned i = 0; i < WII_GPU_HANDOFF_TICKS; i++) {
         wii_gpu_service(&f->gpu);
      }
      WII_CHECK_U32(f->gpu.capture.length, 0u);
      WII_CHECK(!wii_gpu_service_due(&f->gpu));
      while (wii_gpu_worker_step(&f->gpu)) {
      }
      WII_CHECK(wii_gpu_service_due(&f->gpu));
      wii_gpu_service(&f->gpu);
      WII_CHECK(f->irq.flags != 0);
      WII_CHECK(!wii_gpu_service_due(&f->gpu));
      pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F);
   }
   wii_gpu_worker_detach(&f->gpu);
   fixture_free(f);
}

/* Direct pipe writes do not pass wii_gpu_mmio(), and a long chain of blocks
 * can fill the capture before the next tick. */
WII_TEST(gpu_worker_takes_a_full_capture_from_the_direct_pipe)
{
   async_fixture *f = fixture_new();
   wii_gpu_attach_pipe(&f->gpu);
   attach_stepped(f);
   const unsigned tokens = 3u * sizeof(f->capture) / 5u;
   for (unsigned i = 1; i <= tokens; i++) {
      WII_CHECK(wii_mem_write(&f->memory, PIPE, 1, 0x61));
      WII_CHECK(wii_mem_write(&f->memory, PIPE, 4, 0x47000000u | i));
   }
   wii_gpu_sync(&f->gpu);
   WII_CHECK_U32(wii_gpu_lost_bytes(&f->gpu), 0u);
   WII_CHECK_U32(f->gpu.pe_token, tokens);
   wii_gpu_worker_detach(&f->gpu);
   fixture_free(f);
}

WII_TEST(gpu_worker_full_ring_makes_the_guest_wait_and_loses_nothing)
{
   async_fixture *f = fixture_new();
   attach_stepped(f);
   for (unsigned i = 0; i < 200; i++) {
      pipe_bp(f, 0x45000002u);
   }
   WII_CHECK(wii_gpu_sync(&f->gpu)); /* it reports the finish events */
   WII_CHECK(f->gpu.worker.room_waits != 0);
   WII_CHECK_U32((uint32_t) f->gpu.worker.bytes, 1000u);
   WII_CHECK_U32(f->gpu.counts.draw_done, 200u);
   WII_CHECK_U32(f->gpu.counts.unknown, 0u);
   WII_CHECK_U32(wii_gpu_lost_bytes(&f->gpu), 0u);
   wii_gpu_worker_detach(&f->gpu);
   fixture_free(f);
}

WII_TEST(gpu_worker_retrace_syncs_once)
{
   async_fixture *f = fixture_new();
   attach_stepped(f);
   pipe_bp(f, 0x45000002u);
   wii_gpu_retrace(&f->gpu, 0);
   WII_CHECK_U32(f->gpu.counts.draw_done, 0u);
   wii_gpu_retrace(&f->gpu, 1);
   WII_CHECK_U32(f->gpu.counts.draw_done, 1u);
   wii_gpu_worker_detach(&f->gpu);
   fixture_free(f);
}

WII_TEST(gpu_worker_retrace_shows_the_frame_submitted_before_it)
{
   async_fixture *f = fixture_new();
   attach_stepped(f);
   pipe_setup(f);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_sync(&f->gpu);
   WII_CHECK(wii_gpu_take_shown_frame(&f->gpu, true) == NULL);
   pipe_triangle(f);
   pipe_bp(f, 0x52004000u);
   wii_gpu_retrace(&f->gpu, 1);
   WII_CHECK_U32(wii_gpu_frames(&f->gpu), 2u);
   WII_CHECK(wii_gpu_take_shown_frame(&f->gpu, true) != NULL);
   wii_gpu_worker_detach(&f->gpu);
   fixture_free(f);
}

WII_TEST(gpu_worker_detach_keeps_a_partial_command_for_the_synchronous_path)
{
   async_fixture *f = fixture_new();
   attach_stepped(f);
   pipe_write(f, 0x61, 1);
   pipe_write(f, 0x4500, 2);
   wii_gpu_sync(&f->gpu);
   pipe_write(f, 0x00, 1);
   wii_gpu_worker_detach(&f->gpu);
   WII_CHECK_U32(f->gpu.capture.length, 4u);
   pipe_write(f, 0x02, 1);
   WII_CHECK_U32(wii_gpu_service(&f->gpu), GX_FIFO_OK);
   WII_CHECK_U32(f->gpu.counts.draw_done, 1u);
   fixture_free(f);
}

/* Frames drawn from an array the guest rewrites as soon as it has seen draw
 * done, with a ring far smaller than a frame: every vertex must be the value
 * of its own frame. */
static void
run_frames(uint32_t ring_size)
{
   async_fixture *f = fixture_new();
   WII_CHECK(gx_thread_start(&f->thread, &f->gpu, ring_size));
   pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0F);
   pipe_setup(f);
   for (unsigned frame = 1; frame <= 300; frame++) {
      write_array(f, (float) frame);
      for (unsigned draw = 0; draw < 8; draw++) {
         pipe_triangle(f);
         wii_gpu_service(&f->gpu);
      }
      pipe_bp(f, 0x52004000u); /* GX_CopyDisp */
      pipe_bp(f, 0x45000002u);
      unsigned polls = 0;
      while (!(f->irq.flags & WII_GPU_PI_PE_FINISH) && polls++ < 100000000u) {
         wii_gpu_service(&f->gpu);
      }
      WII_CHECK(f->irq.flags & WII_GPU_PI_PE_FINISH);
      pe_write(f, WII_PE_INTERRUPT_STATUS, 0x0B);
      write_array(f, -1.0f); /* reused: the worker must be done with it */
      WII_CHECK_U32(wii_gpu_frames(&f->gpu), frame);
      wii_gpu_sync(&f->gpu);
      const gx_frame *done = wii_gpu_take_frame(&f->gpu);
      WII_CHECK(done != NULL);
      if (done == NULL || done->vertex_count != 24u) {
         WII_CHECK(done != NULL && done->vertex_count == 24u);
         break;
      }
      bool right = true;
      for (unsigned v = 0; v < done->vertex_count; v++) {
         right = right && done->vertices[v].position[0] == (float) frame;
      }
      WII_CHECK(right);
   }
   gx_thread_stop(&f->thread);
   WII_CHECK_U32(f->gpu.counts.primitives, 2400u);
   WII_CHECK_U32(f->gpu.counts.draw_done, 300u);
   WII_CHECK_U32(f->gpu.counts.unknown, 0u);
   WII_CHECK_U32(wii_gpu_lost_bytes(&f->gpu), 0u);
   fixture_free(f);
}

WII_TEST(gpu_worker_thread_draws_each_frame_with_its_own_vertices)
{
   run_frames(256u * 1024u);
}

WII_TEST(gpu_worker_thread_keeps_up_through_a_tiny_ring)
{
   run_frames(32u);
}

/* GX_SetDrawSync followed by polling the token register: the read itself
 * hands the command over. */
WII_TEST(gpu_worker_thread_answers_a_token_poll)
{
   async_fixture *f = fixture_new();
   WII_CHECK(gx_thread_start(&f->thread, &f->gpu, 1024u));
   for (uint32_t token = 1; token <= 500; token++) {
      pipe_bp(f, 0x47000000u | token);
      uint32_t polls = 0;
      while (pe_read(f, WII_PE_TOKEN) != token && polls++ < 100000000u) {
      }
      WII_CHECK_U32(pe_read(f, WII_PE_TOKEN), token);
   }
   gx_thread_stop(&f->thread);
   WII_CHECK_U32(f->gpu.pe_token, 500u);
   fixture_free(f);
}

#define RING_TEST_BYTES 200000u

/* The ring alone, with nothing but its own ordering between the threads (the
 * worker's mutex would hide a missing release under ThreadSanitizer). */
static void *
ring_consumer(void *arg)
{
   gx_ring *ring = arg;
   uint32_t got = 0;
   uint32_t wrong = 0;

   while (got < RING_TEST_BYTES) {
      uint8_t chunk[13];
      const uint32_t n = gx_ring_peek(ring, chunk, sizeof(chunk));
      for (uint32_t i = 0; i < n; i++) {
         wrong += chunk[i] != (uint8_t) ((got + i) * 7u);
      }
      gx_ring_consume(ring, n);
      got += n;
      if (n == 0) {
         sched_yield();
      }
   }
   return (void *) (uintptr_t) wrong;
}

WII_TEST(gx_ring_delivers_every_byte_in_order_between_two_threads)
{
   static uint8_t storage[64];
   static gx_ring ring;
   pthread_t consumer;
   uint32_t sent = 0;
   void *wrong = NULL;

   WII_CHECK(gx_ring_init(&ring, storage, sizeof(storage)));
   WII_CHECK(pthread_create(&consumer, NULL, ring_consumer, &ring) == 0);
   while (sent < RING_TEST_BYTES) {
      uint8_t chunk[29];
      uint32_t n = sizeof(chunk) < RING_TEST_BYTES - sent ? sizeof(chunk)
                                                          : RING_TEST_BYTES - sent;
      for (uint32_t i = 0; i < n; i++) {
         chunk[i] = (uint8_t) ((sent + i) * 7u);
      }
      n = gx_ring_write(&ring, chunk, n);
      sent += n;
      if (n == 0) {
         sched_yield();
      }
   }
   WII_CHECK(pthread_join(consumer, &wrong) == 0);
   WII_CHECK_U32((uint32_t) (uintptr_t) wrong, 0u);
   WII_CHECK_U32(gx_ring_used(&ring), 0u);
}
