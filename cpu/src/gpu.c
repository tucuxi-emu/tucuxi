/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file
 * @brief Guest GX device: capture, decode, PE interrupts and frames.
 */

#include "wii/gpu.h"

#include <string.h>

#define BP_DRAW_DONE 0x45u
#define BP_TOKEN 0x47u
#define BP_TOKEN_INTERRUPT 0x48u
#define BP_COPY_EXECUTE 0x52u
#define BP_DRAW_DONE_BIT 0x02u
#define BP_COPY_TO_XFB (1u << 14)

/* PI: the buffer the write-gather pipe writes to. */
#define PI_FIFO_BASE 0xCC00300Cu
#define PI_FIFO_END 0xCC003010u
#define PI_FIFO_WRITE 0xCC003014u
#define PI_FIFO_ADDRESS 0x1FFFFFE0u
#define PI_FIFO_WRAPPED 0x20000000u

/* CP registers, as indices of 16-bit words. */
#define CP_CONTROL 1u
#define CP_CONTROL_READ 0x01u
#define CP_CONTROL_LINK 0x10u
#define CP_FIFO_BASE 0x10u
#define CP_FIFO_END 0x12u
#define CP_FIFO_DISTANCE 0x18u
#define CP_FIFO_READ 0x1Cu

#define PE_ENABLE_MASK 0x03u
#define PE_TOKEN_ENABLE 0x01u
#define PE_FINISH_ENABLE 0x02u
#define PE_TOKEN_PENDING 0x04u
#define PE_FINISH_PENDING 0x08u

/* The direct path must cover exactly the addresses gx_mmio() treats as the
 * pipe. */
typedef char pipe_range_matches[WII_PIPE_BASE == GX_PIPE_BASE &&
                                WII_PIPE_SIZE == GX_PIPE_SIZE ? 1 : -1];

/* Host pointer to `size` bytes of guest memory at a physical (or any
 * cached/uncached virtual) address, or NULL if the span is not all RAM. */
static const uint8_t *
guest_span(const wii_memory *memory, uint32_t address, uint32_t size)
{
   const uint32_t physical = address & 0x3FFFFFFFu;
   if (physical < memory->mem1_size && size <= memory->mem1_size - physical) {
      return memory->mem1 + physical;
   }
   if (physical >= 0x10000000u) {
      const uint32_t offset = physical - 0x10000000u;
      if (offset < memory->mem2_size && size <= memory->mem2_size - offset) {
         return memory->mem2 + offset;
      }
   }
   return NULL;
}

/* gx_memory_read adapter: lets the frame builder resolve indexed vertex
 * attributes from CP arrays in guest RAM. */
static const uint8_t *
read_guest(void *user, uint32_t address, uint32_t size)
{
   const wii_gpu *gpu = user;
   return guest_span(gpu->memory, address, size);
}

/* For the builder: which texels may have changed. */
static uint32_t
next_epoch(void *user)
{
   const wii_gpu *gpu = user;
   return wii_mem_next_epoch(gpu->memory);
}

static bool
written_since(void *user, uint32_t address, uint32_t size, uint32_t epoch)
{
   const wii_gpu *gpu = user;
   return wii_mem_written_since(gpu->memory, address, size, epoch);
}

static void
count(uint32_t *counter)
{
   if (*counter != UINT32_MAX) {
      (*counter)++;
   }
}

static gx_frame *
building_frame(wii_gpu *gpu)
{
   return gpu->frames[gpu->building];
}

/* Lines looked at in a checksum: every seventh, so that each row of a text
 * console's 16-line characters is hit at least twice. */
#define XFB_CHECK_LINES 7u

static bool
xfb_check(const wii_gpu *gpu, const wii_gpu_xfb_copy *copy, uint32_t *check)
{
   uint32_t sum = 0;

   for (uint32_t line = 0; line < copy->lines; line += XFB_CHECK_LINES) {
      const uint8_t *bytes = guest_span(gpu->memory, copy->address + line * copy->stride,
                                        copy->width);
      if (!bytes) {
         return false;
      }
      for (uint32_t i = 0; i + 4u <= copy->width; i += 4u) {
         uint32_t word;
         memcpy(&word, bytes + i, sizeof(word));
         sum = (((sum << 5) | (sum >> 27)) ^ word) * 0x9E3779B1u;
      }
   }
   *check = sum;
   return true;
}

/* Remember a copy to an XFB, for wii_gpu_owns_xfb(). */
static void
note_xfb_copy(wii_gpu *gpu)
{
   gx_efb_copy source;
   if (!gx_bp_efb_copy(&gpu->builder.bp, &source)) {
      return;
   }
   /* Nothing drawn since the EFB was cleared: an empty screen. */
   const bool empty = building_frame(gpu)->draw_count == 0 &&
                      building_frame(gpu)->dropped_draws == 0 && gpu->xfb_cleared;
   gpu->xfb_cleared = source.clear;

   wii_gpu_xfb_copy *copy = NULL;
   for (uint32_t i = 0; i < WII_GPU_XFB_COPIES && !copy; i++) {
      if (gpu->xfb_copies[i].lines != 0 &&
          gpu->xfb_copies[i].address == source.dest_address) {
         copy = &gpu->xfb_copies[i];
      }
   }
   if (!copy) {
      copy = &gpu->xfb_copies[gpu->xfb_next];
      gpu->xfb_next = (gpu->xfb_next + 1u) % WII_GPU_XFB_COPIES;
   }
   const uint32_t scale = gpu->builder.bp.regs[GX_BP_EFB_Y_SCALE] & 0x1FFu;
   copy->address = source.dest_address;
   copy->stride = source.dest_stride << 5;
   copy->width = source.width * 2u;
   copy->lines = source.scale_invert && scale ? source.height * 256u / scale : source.height;
   if (empty || !xfb_check(gpu, copy, &copy->check)) {
      copy->lines = 0;
   }
}

/* The log of the frame being built, while there is one. */
static gx_command_log *
building_log(wii_gpu *gpu)
{
   return gpu->logging ? &gpu->logs[gpu->building] : NULL;
}

static void
start_log(wii_gpu *gpu)
{
   gx_command_log_start(&gpu->logs[gpu->building], &gpu->decoder.cp, &gpu->builder.bp,
                        &gpu->builder.xf, gpu->log_clock());
}

/* The logs go with the frames: the one that was built was added to the one
 * before it, or gave way to it, or is complete itself. */
static void
complete_log(wii_gpu *gpu, unsigned built, uint32_t draws_before, bool added)
{
   if (gpu->logging) {
      gx_command_log *log = &gpu->logs[built];
      log->ended = gpu->log_clock();
      if (added) {
         gx_command_log_append(&gpu->logs[built ^ 1u], log, draws_before);
      }
      start_log(gpu);
   } else if (__atomic_load_n(&gpu->log_wanted, __ATOMIC_ACQUIRE)) {
      __atomic_store_n(&gpu->log_wanted, 0u, __ATOMIC_RELAXED);
      gpu->logging = true;
      gpu->logs[gpu->building ^ 1u].whole = false;
      start_log(gpu);
   }
}

static void
complete_frame(wii_gpu *gpu)
{
   gx_frame *frame = building_frame(gpu);
   if (frame->draw_count == 0 && frame->dropped_draws == 0) {
      return;
   }
   gpu->dropped_draws += frame->dropped_draws;
   gx_frame *untaken = gpu->frame_ready ? gpu->frames[gpu->building ^ 1u] : NULL;
   const bool keep = untaken && gx_frame_copies_to_texture(untaken);
   const unsigned built = gpu->building;
   const uint32_t draws_before = untaken ? untaken->draw_count : 0;
   bool added = false;
   if ((keep || (untaken && gx_frame_copies_previous(frame))) &&
       ((added = gx_frame_append(untaken, frame)) ||
        (keep && !gx_frame_copies_to_texture(frame)))) {
      /* A picture nobody took is no loss, but a texture made from it is drawn
       * with later. The two are one frame now; or, if they do not fit in
       * one, the picture gives way. */
      gx_frame_clear(frame);
   } else {
      gpu->building ^= 1u;
      gx_frame_clear(building_frame(gpu));
      gpu->builder.frame = building_frame(gpu);
   }
   complete_log(gpu, built, draws_before, added);
   gpu->frame_ready = true;
   gpu->frame_shown = false;
   count(&gpu->frames_completed);
   __atomic_store_n(&gpu->frames_published, gpu->frames_completed, __ATOMIC_RELEASE);
}

/* The guest's thread only: it owns the PE bits and the interrupt controller. */
static void
raise_pe(wii_gpu *gpu, uint16_t pending, uint16_t enable, uint32_t cause)
{
   gpu->pe_pending |= pending;
   if ((gpu->pe_control & enable) && gpu->irq) {
      wii_irq_raise(gpu->irq, cause);
   }
}

/* An interrupt's PI line is up while it is pending and enabled. */
static void
update_pe_line(wii_gpu *gpu, uint16_t pending, uint16_t enable, uint32_t cause)
{
   if (!gpu->irq) {
      return;
   }
   if ((gpu->pe_pending & pending) && (gpu->pe_control & enable)) {
      wii_irq_raise(gpu->irq, cause);
   } else {
      wii_irq_clear(gpu->irq, cause);
   }
}

/* Count an event for the guest's thread; only the worker writes these. */
static void
publish_event(uint32_t *events)
{
   const uint32_t next = __atomic_load_n(events, __ATOMIC_RELAXED) + 1u;
   __atomic_store_n(events, next, __ATOMIC_RELEASE);
}

static void
draw_done(wii_gpu *gpu)
{
   if (gpu->worker.attached) {
      publish_event(&gpu->worker.finish_events);
   } else {
      raise_pe(gpu, PE_FINISH_PENDING, PE_FINISH_ENABLE, WII_GPU_PI_PE_FINISH);
   }
}

static void
set_token(wii_gpu *gpu, uint16_t token, bool interrupt)
{
   if (gpu->worker.attached) {
      __atomic_store_n(&gpu->worker.token, token, __ATOMIC_RELAXED);
      if (interrupt) {
         publish_event(&gpu->worker.token_events);
      }
      return;
   }
   gpu->pe_token = token;
   if (interrupt) {
      raise_pe(gpu, PE_TOKEN_PENDING, PE_TOKEN_ENABLE, WII_GPU_PI_PE_TOKEN);
   }
}

static void
on_cp(void *user, uint8_t command, uint32_t value)
{
   wii_gpu *gpu = user;
   gx_command_log *log = building_log(gpu);
   if (log) {
      gx_command_log_cp(log, command, value);
   }
   count(&gpu->counts.cp);
}

static void
on_xf(void *user, uint16_t address, const uint8_t *values, unsigned words)
{
   wii_gpu *gpu = user;
   gx_command_log *log = building_log(gpu);
   if (log) {
      gx_command_log_xf(log, address, values, words);
   }
   count(&gpu->counts.xf);
   gx_frame_builder_on_xf(&gpu->builder, address, values, words);
}

/* Indexed XF loads copy words from a CP array (12-15) in guest memory. */
static void
on_indexed_xf(void *user, gx_indexed_array array, uint32_t index, uint16_t address,
              unsigned words)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.indexed);
   const gx_cp_state *cp = &gpu->decoder.cp;
   const uint32_t source = cp->array_base[array] + index * cp->array_stride[array];
   const uint8_t *bytes = guest_span(gpu->memory, source, words * 4u);
   if (bytes) {
      gx_command_log *log = building_log(gpu);
      if (log) {
         gx_command_log_xf(log, address, bytes, words);
      }
      gx_frame_builder_on_xf(&gpu->builder, address, bytes, words);
   }
}

static void
on_bp(void *user, uint8_t command, uint32_t value)
{
   wii_gpu *gpu = user;
   gx_command_log *log = building_log(gpu);
   if (log) {
      gx_command_log_bp(log, command, value);
   }
   count(&gpu->counts.bp);
   gx_frame_builder_on_bp(&gpu->builder, command, value);
   switch (command) {
   case BP_DRAW_DONE:
      if (value & BP_DRAW_DONE_BIT) {
         /* Not the end of the picture: a guest may wait after every draw. */
         count(&gpu->counts.draw_done);
         draw_done(gpu);
      }
      break;
   case BP_TOKEN:
      set_token(gpu, (uint16_t) value, false);
      break;
   case BP_TOKEN_INTERRUPT:
      set_token(gpu, (uint16_t) value, true);
      break;
   case BP_COPY_EXECUTE:
      if (value & BP_COPY_TO_XFB) {
         note_xfb_copy(gpu);
         complete_frame(gpu);
      }
      break;
   default:
      break;
   }
}

static void
on_primitive(void *user, const gx_primitive_command *command, const uint8_t *vertices)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.primitives);
   gpu->counts.vertices += command->count;
   gx_command_log *log = building_log(gpu);
   if (!log) {
      gx_frame_builder_on_primitive(&gpu->builder, command, vertices);
      return;
   }
   const gx_frame *frame = building_frame(gpu);
   const uint32_t dropped = frame->dropped_draws;
   gx_command_time time = {
      .kind = GX_COMMAND_PRIMITIVE, .offset = log->length, .size = command->count
   };
   gx_command_log_primitive(log, command, vertices);
   const uint64_t start = gpu->log_clock();
   gx_frame_builder_on_primitive(&gpu->builder, command, vertices);
   time.ticks = (uint32_t) (gpu->log_clock() - start);
   time.what = frame->dropped_draws != dropped || frame->draw_count == 0
                  ? GX_COMMAND_NO_DRAW : frame->draw_count - 1u;
   gx_command_log_time(log, &time);
}

static gx_list_action
on_display_list(void *user, gx_fifo_decoder *decoder, uint32_t address, uint32_t size)
{
   wii_gpu *gpu = user;
   count(&gpu->counts.lists);
   const uint8_t *bytes = guest_span(gpu->memory, address, size);
   if (!bytes) {
      count(&gpu->lists_missing);
      return GX_LIST_CONTINUE;
   }
   gx_command_log *log = building_log(gpu);
   if (!log) {
      gx_fifo_decode_list(decoder, bytes, size);
      return GX_LIST_CONTINUE;
   }
   gx_command_time time = {
      .kind = GX_COMMAND_LIST, .offset = log->length, .what = address, .size = size
   };
   const uint64_t start = gpu->log_clock();
   gx_fifo_decode_list(decoder, bytes, size);
   time.ticks = (uint32_t) (gpu->log_clock() - start);
   /* Unless the frame ended in the list. */
   if (building_log(gpu) == log && log->started <= start) {
      gx_command_log_time(log, &time);
   }
   return GX_LIST_CONTINUE;
}

static void
on_misc(void *user, uint8_t opcode)
{
   wii_gpu *gpu = user;
   (void) opcode;
   count(&gpu->counts.misc);
}

static void
on_unknown(void *user, uint8_t opcode)
{
   wii_gpu *gpu = user;
   (void) opcode;
   count(&gpu->counts.unknown);
}

bool
wii_gpu_init(wii_gpu *gpu, wii_memory *memory, wii_irq *irq,
             uint8_t *capture_buffer, uint32_t capture_capacity, gx_frame frames[2])
{
   if (!gpu || !memory || !capture_buffer || !frames) {
      return false;
   }
   memset(gpu, 0, sizeof(*gpu));
   gpu->memory = memory;
   gpu->irq = irq;
   gpu->frames[0] = &frames[0];
   gpu->frames[1] = &frames[1];
   gx_frame_clear(&frames[0]);
   gx_frame_clear(&frames[1]);
   if (!gx_fifo_capture_init(&gpu->capture, capture_buffer, capture_capacity) ||
       !gx_fifo_capture_init(&gpu->fifo.held, gpu->fifo.held_bytes,
                             sizeof(gpu->fifo.held_bytes))) {
      return false;
   }

   gx_fifo_callbacks callbacks;
   memset(&callbacks, 0, sizeof(callbacks));
   callbacks.user = gpu;
   callbacks.on_cp = on_cp;
   callbacks.on_xf = on_xf;
   callbacks.on_indexed_xf = on_indexed_xf;
   callbacks.on_bp = on_bp;
   callbacks.on_primitive = on_primitive;
   callbacks.on_display_list = on_display_list;
   callbacks.on_misc = on_misc;
   callbacks.on_unknown = on_unknown;
   if (!gx_fifo_decoder_init(&gpu->decoder, &callbacks) ||
       !gx_frame_builder_init(&gpu->builder, &gpu->decoder, building_frame(gpu))) {
      return false;
   }
   gx_frame_builder_set_memory(&gpu->builder, read_guest, gpu);
   gx_frame_builder_set_writes(&gpu->builder, next_epoch, written_since);
   gx_frame_builder_set_tmem(&gpu->builder, gpu->tmem);
   return true;
}

/* Give the worker everything captured, waiting for room as needed. */
static void
hand_over(wii_gpu *gpu)
{
   wii_gpu_worker *worker = &gpu->worker;
   uint32_t sent = 0;

   worker->held_services = 0;
   while (sent < gpu->capture.length) {
      const uint32_t n = gx_ring_write(&worker->ring, gpu->capture.bytes + sent,
                                       gpu->capture.length - sent);
      if (n != 0) {
         sent += n;
         worker->hand_overs++;
         worker->hooks.wake(worker->hooks.user);
      } else {
         worker->room_waits++;
         worker->hooks.wait(worker->hooks.user);
      }
   }
   worker->bytes += sent;
   gpu->capture.length = 0;
   gpu->capture.wanted = 0;
}

/* Raise what the worker has reported. The counters are read first, with
 * acquire, so the token is at least as new as the interrupt it belongs to and
 * the guest's later writes follow the worker's reads. */
static bool
apply_events(wii_gpu *gpu)
{
   wii_gpu_worker *worker = &gpu->worker;
   const uint32_t finish = __atomic_load_n(&worker->finish_events, __ATOMIC_ACQUIRE);
   const uint32_t token = __atomic_load_n(&worker->token_events, __ATOMIC_ACQUIRE);
   bool raised = false;

   gpu->pe_token = (uint16_t) __atomic_load_n(&worker->token, __ATOMIC_RELAXED);
   if (finish != worker->finish_seen) {
      worker->finish_seen = finish;
      raise_pe(gpu, PE_FINISH_PENDING, PE_FINISH_ENABLE, WII_GPU_PI_PE_FINISH);
      raised = true;
   }
   if (token != worker->token_seen) {
      worker->token_seen = token;
      raise_pe(gpu, PE_TOKEN_PENDING, PE_TOKEN_ENABLE, WII_GPU_PI_PE_TOKEN);
      raised = true;
   }
   return raised;
}

/* Write the recorded bytes to the program's buffer, whole bursts only. */
static void
write_bursts(wii_gpu *gpu)
{
   wii_gpu_fifo *fifo = &gpu->fifo;
   gx_fifo_capture *held = &fifo->held;
   uint32_t done = 0;

   for (; held->length - done >= WII_GPU_BURST; done += WII_GPU_BURST) {
      uint8_t *burst = (uint8_t *) guest_span(gpu->memory, fifo->write, WII_GPU_BURST);
      if (burst) {
         memcpy(burst, held->bytes + done, WII_GPU_BURST);
         wii_mem_note_write(gpu->memory, fifo->write, WII_GPU_BURST);
         fifo->recorded += WII_GPU_BURST;
      } else {
         held->lost_bytes += WII_GPU_BURST;
      }
      if (fifo->write == fifo->end) {
         fifo->write = fifo->base;
         fifo->wrapped = true;
      } else {
         fifo->write += WII_GPU_BURST;
      }
   }
   memmove(held->bytes, held->bytes + done, held->length - done);
   held->length -= done;
}

/* A pipe write found no room: a worker can take what was captured, and what is
 * recorded goes to memory. */
static void
pipe_make_room(void *user)
{
   wii_gpu *gpu = user;
   if (gpu->fifo.recording) {
      write_bursts(gpu);
   } else if (gpu->worker.attached) {
      hand_over(gpu);
   }
}

/* Point the direct path at the capture or at the recording. */
static void
aim_pipe(wii_gpu *gpu)
{
   gx_fifo_capture *to = gpu->fifo.recording ? &gpu->fifo.held : &gpu->capture;
   gpu->pipe = (wii_pipe) {
      .bytes = &to->bytes,
      .capacity = &to->capacity,
      .length = &to->length,
      .write_count = &gpu->capture.write_count,
      .lost_bytes = &to->lost_bytes,
      .slot_mask = &gpu->capture.pipe_slot_mask,
      .make_room = pipe_make_room,
      .user = gpu,
   };
}

/* Capture bytes that come from memory, behind what the pipe captured. */
static void
capture_span(wii_gpu *gpu, const uint8_t *bytes, uint32_t size)
{
   gx_fifo_capture *capture = &gpu->capture;

   while (size != 0) {
      if (capture->length == capture->capacity) {
         if (gpu->worker.attached) {
            hand_over(gpu);
         } else {
            gx_fifo_capture_drain(capture, &gpu->decoder);
         }
      }
      uint32_t n = capture->capacity - capture->length;
      if (n == 0) {
         capture->lost_bytes += size;
         return;
      }
      n = n < size ? n : size;
      memcpy(capture->bytes + capture->length, bytes, n);
      capture->length += n;
      bytes += n;
      size -= n;
   }
}

static uint32_t
cp_address(const wii_gpu_fifo *fifo, unsigned reg)
{
   return ((uint32_t) fifo->cp[reg + 1u] << 16 | fifo->cp[reg]) & PI_FIFO_ADDRESS;
}

/* The GPU may read its FIFO: give it what a program recorded there. */
static void
read_fifo(wii_gpu *gpu)
{
   wii_gpu_fifo *fifo = &gpu->fifo;
   const uint32_t base = cp_address(fifo, CP_FIFO_BASE);
   const uint32_t end = cp_address(fifo, CP_FIFO_END);
   uint32_t read = cp_address(fifo, CP_FIFO_READ);
   uint32_t left = cp_address(fifo, CP_FIFO_DISTANCE);

   if (left == 0 || end < base || read < base || read > end ||
       left > end - base + WII_GPU_BURST) {
      return;
   }
   while (left != 0) {
      const uint32_t room = end + WII_GPU_BURST - read;
      const uint32_t n = left < room ? left : room;
      const uint8_t *bytes = guest_span(gpu->memory, read, n);
      if (bytes) {
         capture_span(gpu, bytes, n);
         fifo->read_back += n;
      }
      left -= n;
      read = n == room ? base : read + n;
   }
   fifo->cp[CP_FIFO_DISTANCE] = fifo->cp[CP_FIFO_DISTANCE + 1u] = 0;
   fifo->cp[CP_FIFO_READ] = (uint16_t) read;
   fifo->cp[CP_FIFO_READ + 1u] = (uint16_t) (read >> 16);
}

/* The pipe is linked to the GPU, or not, or has got a buffer. */
static void
update_link(wii_gpu *gpu)
{
   wii_gpu_fifo *fifo = &gpu->fifo;
   const bool recording = fifo->given && !(fifo->cp[CP_CONTROL] & CP_CONTROL_LINK);

   if (recording == fifo->recording) {
      return;
   }
   if (fifo->recording) {
      /* What does not fill a burst is still in the pipe. */
      write_bursts(gpu);
      capture_span(gpu, fifo->held.bytes, fifo->held.length);
      fifo->held.length = 0;
   }
   fifo->recording = recording;
   aim_pipe(gpu);
}

static bool
pi_fifo_mmio(wii_gpu *gpu, uint32_t address, bool write, uint32_t *value)
{
   wii_gpu_fifo *fifo = &gpu->fifo;

   write_bursts(gpu);
   if (!write) {
      *value = address == PI_FIFO_BASE ? fifo->base
               : address == PI_FIFO_END ? fifo->end
               : fifo->write | (fifo->wrapped ? PI_FIFO_WRAPPED : 0u);
      return true;
   }
   const uint32_t target = *value & PI_FIFO_ADDRESS;
   if (address == PI_FIFO_BASE) {
      fifo->base = target;
   } else if (address == PI_FIFO_END) {
      fifo->end = target;
   } else {
      fifo->write = target;
      fifo->wrapped = false;
      fifo->given = true;
      update_link(gpu);
   }
   return true;
}

/* The FIFO always looks empty and the GPU ready: other registers read as 0. */
static void
cp_mmio(wii_gpu *gpu, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_gpu_fifo *fifo = &gpu->fifo;
   const unsigned reg = (address - WII_CP_BASE) / 2u;

   if (!write) {
      *value = size == 2 && reg >= CP_FIFO_BASE ? fifo->cp[reg] : 0u;
      return;
   }
   if (size != 2) {
      return;
   }
   fifo->cp[reg] = (uint16_t) *value;
   if (reg == CP_CONTROL) {
      if (*value & CP_CONTROL_READ) {
         read_fifo(gpu);
      }
      update_link(gpu);
   }
}

void
wii_gpu_set_logs(wii_gpu *gpu, gx_command_log logs[2], uint64_t (*clock)(void))
{
   gpu->logs = logs;
   gpu->log_clock = clock;
}

void
wii_gpu_want_log(wii_gpu *gpu)
{
   if (gpu->logs && gpu->log_clock) {
      __atomic_store_n(&gpu->log_wanted, 1u, __ATOMIC_RELEASE);
   }
}

const gx_command_log *
wii_gpu_take_log(wii_gpu *gpu)
{
   const gx_command_log *log = gpu->logging ? &gpu->logs[gpu->building ^ 1u] : NULL;
   if (!log || !log->whole) {
      return NULL;
   }
   gpu->logging = false;
   return log;
}

void
wii_gpu_attach_pipe(wii_gpu *gpu)
{
   if (!gpu || !gpu->memory) {
      return;
   }
   aim_pipe(gpu);
   gpu->memory->pipe = &gpu->pipe;
}

bool
wii_gpu_worker_attach(wii_gpu *gpu, uint8_t *ring, uint32_t ring_size, uint8_t *staging,
                      uint32_t staging_size, const wii_gpu_worker_hooks *hooks)
{
   if (!gpu || gpu->worker.attached || !staging || staging_size == 0 || !hooks ||
       !hooks->wake || !hooks->wait) {
      return false;
   }
   wii_gpu_worker *worker = &gpu->worker;
   memset(worker, 0, sizeof(*worker));
   if (!gx_ring_init(&worker->ring, ring, ring_size) ||
       !gx_fifo_capture_init(&worker->staging, staging, staging_size)) {
      return false;
   }
   worker->hooks = *hooks;
   worker->token = gpu->pe_token;
   worker->attached = true;
   return true;
}

bool
wii_gpu_worker_step(wii_gpu *gpu)
{
   wii_gpu_worker *worker = &gpu->worker;
   gx_fifo_capture *staging = &worker->staging;
   uint32_t room = staging->capacity - staging->length;

   if (room == 0) {
      /* A command longer than the buffer, or a stream stopped on an error:
       * the synchronous capture would be full and refuse these too. */
      uint8_t dropped[256];
      const uint32_t n = gx_ring_peek(&worker->ring, dropped, sizeof(dropped));
      staging->lost_bytes += n;
      gx_ring_consume(&worker->ring, n);
      return n != 0;
   }
   if (room > WII_GPU_WORKER_CHUNK) {
      room = WII_GPU_WORKER_CHUNK;
   }
   const uint32_t n = gx_ring_peek(&worker->ring, staging->bytes + staging->length, room);
   if (n == 0) {
      return false;
   }
   staging->length += n;
   const gx_fifo_status status = gx_fifo_capture_drain(staging, &gpu->decoder);
   __atomic_store_n(&worker->status, (uint32_t) status, __ATOMIC_RELAXED);
   /* Released only now: an empty ring means everything has been decoded. */
   gx_ring_consume(&worker->ring, n);
   return true;
}

void
wii_gpu_worker_detach(wii_gpu *gpu)
{
   if (!gpu || !gpu->worker.attached) {
      return;
   }
   wii_gpu_worker *worker = &gpu->worker;
   /* Nobody else runs the worker's side now: do its part here. */
   uint32_t sent = 0;
   do {
      sent += gx_ring_write(&worker->ring, gpu->capture.bytes + sent,
                            gpu->capture.length - sent);
      while (wii_gpu_worker_step(gpu)) {
      }
   } while (sent < gpu->capture.length);
   worker->bytes += sent;
   apply_events(gpu);
   worker->attached = false;

   gx_fifo_capture *staging = &worker->staging;
   uint32_t keep = staging->length;
   if (keep > gpu->capture.capacity) {
      staging->lost_bytes += keep;
      keep = 0;
   }
   memcpy(gpu->capture.bytes, staging->bytes, keep);
   gpu->capture.length = keep;
   gpu->capture.wanted = keep ? staging->wanted : 0;
   gpu->capture.lost_bytes += staging->lost_bytes;
   staging->lost_bytes = 0;
}

bool
wii_gpu_sync(wii_gpu *gpu)
{
   if (!gpu->worker.attached) {
      wii_gpu_service(gpu);
      return false;
   }
   wii_gpu_worker *worker = &gpu->worker;
   hand_over(gpu);
   if (gx_ring_used(&worker->ring) != 0) {
      worker->sync_waits++;
      do {
         worker->hooks.wait(worker->hooks.user);
      } while (gx_ring_used(&worker->ring) != 0);
   }
   return apply_events(gpu);
}

void
wii_gpu_retrace(wii_gpu *gpu, uint32_t retraces)
{
   if (retraces == gpu->worker.retraces) {
      return;
   }
   gpu->worker.retraces = retraces;
   if (gpu->worker.attached) {
      wii_gpu_sync(gpu);
   }
   /* The worker is idle, so its frames are this thread's to look at. */
   gpu->frame_shown = gpu->frame_ready;
}

bool
wii_gpu_owns_xfb(wii_gpu *gpu, uint32_t address)
{
   if (!gpu) {
      return false;
   }
   if (gpu->worker.attached) {
      wii_gpu_sync(gpu);
   }
   const uint32_t physical = address & 0x3FFFFFFFu;
   for (uint32_t i = 0; i < WII_GPU_XFB_COPIES; i++) {
      const wii_gpu_xfb_copy *copy = &gpu->xfb_copies[i];
      uint32_t check;
      if (physical >= copy->address &&
          physical - copy->address < copy->lines * copy->stride) {
         return xfb_check(gpu, copy, &check) && check == copy->check;
      }
   }
   return false;
}

uint32_t
wii_gpu_frames(const wii_gpu *gpu)
{
   return __atomic_load_n(&gpu->frames_published, __ATOMIC_ACQUIRE);
}

uint32_t
wii_gpu_lost_bytes(const wii_gpu *gpu)
{
   return gpu->capture.lost_bytes + gpu->fifo.held.lost_bytes +
          (gpu->worker.attached ? gpu->worker.staging.lost_bytes : 0);
}

bool
wii_gpu_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_gpu *gpu = ctx;
   if (!gpu || !value) {
      return false;
   }

   if (address >= WII_PE_BASE && address < WII_PE_BASE + WII_PE_SIZE) {
      /* A guest polling a sync point: send what it waits for and look. Not
       * before a write, which would clear an event the guest has not seen. */
      if (!write && gpu->worker.attached) {
         hand_over(gpu);
         apply_events(gpu);
      }
      if (address == WII_PE_INTERRUPT_STATUS && size == 2) {
         if (write) {
            /* Writing a pending bit acknowledges it. */
            gpu->pe_control = (uint16_t) (*value & PE_ENABLE_MASK);
            gpu->pe_pending &= (uint16_t) ~(*value & (PE_TOKEN_PENDING | PE_FINISH_PENDING));
            update_pe_line(gpu, PE_TOKEN_PENDING, PE_TOKEN_ENABLE, WII_GPU_PI_PE_TOKEN);
            update_pe_line(gpu, PE_FINISH_PENDING, PE_FINISH_ENABLE, WII_GPU_PI_PE_FINISH);
         } else {
            /* The pending bits are write only: a handler that writes back what
             * it read must not acknowledge the other interrupt too. */
            *value = gpu->pe_control;
         }
         return true;
      }
      if (address == WII_PE_TOKEN && size == 2 && !write) {
         *value = gpu->pe_token;
         return true;
      }
      /* Other PE registers (z/alpha config, perf counters) read as zero. */
      if (!write) {
         *value = 0;
      }
      return true;
   }

   if (size == 4 && (address == PI_FIFO_BASE || address == PI_FIFO_END ||
                     address == PI_FIFO_WRITE)) {
      return pi_fifo_mmio(gpu, address, write, value);
   }
   if (address >= WII_CP_BASE && address < WII_CP_BASE + WII_CP_SIZE) {
      cp_mmio(gpu, address, size, write, value);
      return true;
   }
   if (gpu->fifo.recording) {
      gx_fifo_capture *held = &gpu->fifo.held;
      if (write && held->capacity - held->length < 4u) {
         write_bursts(gpu);
      }
      return gx_mmio(held, address, size, write, value);
   }
   if (gpu->worker.attached && write && gpu->capture.capacity - gpu->capture.length < 4u) {
      hand_over(gpu);
   }
   return gx_mmio(&gpu->capture, address, size, write, value);
}

gx_fifo_status
wii_gpu_service(wii_gpu *gpu)
{
   if (!gpu) {
      return GX_FIFO_INVALID_ARGUMENT;
   }
   if (gpu->worker.attached) {
      wii_gpu_worker *worker = &gpu->worker;
      worker->services++;
      if (gpu->capture.length != 0 &&
          (gpu->capture.length >= WII_GPU_HANDOFF_BYTES ||
           ++worker->held_services >= WII_GPU_HANDOFF_TICKS)) {
         hand_over(gpu);
      }
      apply_events(gpu);
      return (gx_fifo_status) __atomic_load_n(&worker->status, __ATOMIC_RELAXED);
   }
   return gx_fifo_capture_drain(&gpu->capture, &gpu->decoder);
}

const gx_frame *
wii_gpu_take_frame(wii_gpu *gpu)
{
   if (!gpu || !gpu->frame_ready) {
      return NULL;
   }
   gpu->frame_ready = false;
   gpu->frame_shown = false;
   return gpu->frames[gpu->building ^ 1u];
}

const gx_frame *
wii_gpu_take_shown_frame(wii_gpu *gpu, bool retraces)
{
   return gpu && (gpu->frame_shown || !retraces) ? wii_gpu_take_frame(gpu) : NULL;
}

gx_frame *
wii_gpu_exchange_frame(wii_gpu *gpu, gx_frame *empty)
{
   gx_frame *frame = gpu->frames[gpu->building ^ 1u];
   gx_frame_clear(empty);
   gpu->frames[gpu->building ^ 1u] = empty;
   return frame;
}

const gx_frame *
wii_gpu_last_frame(const wii_gpu *gpu)
{
   if (!gpu || gpu->frames_completed == 0) {
      return NULL;
   }
   return gpu->frames[gpu->building ^ 1u];
}

const gx_frame *
wii_gpu_pending_frame(const wii_gpu *gpu)
{
   return gpu ? gpu->frames[gpu->building] : NULL;
}
