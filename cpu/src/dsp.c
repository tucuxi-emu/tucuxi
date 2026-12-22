/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/dsp.h"

#include <string.h>

#define REG_TO_DSP_H 0u
#define REG_TO_DSP_L 1u
#define REG_TO_CPU_H 2u
#define REG_TO_CPU_L 3u
#define REG_CSR      5u

#define REG_AUDIO_DMA_H      0x18u /* 0xCC005030 */
#define REG_AUDIO_DMA_L      0x19u
#define REG_AUDIO_DMA_LENGTH 0x1Bu /* 0xCC005036 */

#define CSR_HALT      0x0004u
#define CSR_AIDINT    0x0008u
#define CSR_AIDINTMSK 0x0010u
#define CSR_DSPINT    0x0080u
#define CSR_DSPINTMSK 0x0100u
#define CSR_DSPINIT   0x0800u
/* Interrupt bits cleared by writing 1: AIDINT, ARINT, DSPINT. */
#define CSR_W1C       0x00A8u

#define ROM_GREETING  0x8071FEEDu
#define INIT_GREETING 0x80544348u
#define ROM_UPLOAD    0x80F30000u
#define ROM_ADDRESS   0x80F3A001u
#define ROM_LENGTH    0x80F3A002u
#define ROM_IMEM      0x80F3C002u
#define ROM_DMEM      0x80F3B002u
#define ROM_BOOT      0x80F3D001u

#define AX_INIT       0xDCD10000u
#define AX_RESUMED    0xDCD10001u
#define AX_YIELD      0xDCD10002u
#define AX_SYNC       0xDCD10004u
#define AX_RESUME     0xCDD10000u
#define AX_RESET      0xCDD10002u
#define AX_LIST       0xBABE0000u

#define TB_HZ 60750000ull
#define AICR_RATE 0x40u /* audio DMA: set for 32 kHz, clear for 48 kHz */

#define MIXER_INIT    0xDCD10000u
#define MIXER_DONE    0xDCD10004u
#define MIXER_ENDED   0xDCD10003u

static uint64_t
now(const wii_dsp *dsp)
{
   return dsp->tb ? *dsp->tb : 0u;
}

static void
update_irq(wii_dsp *dsp)
{
   if (!dsp->irq) {
      return;
   }
   const uint16_t csr = dsp->regs[REG_CSR];
   if (((csr & CSR_DSPINT) && (csr & CSR_DSPINTMSK)) ||
       ((csr & CSR_AIDINT) && (csr & CSR_AIDINTMSK))) {
      wii_irq_raise(dsp->irq, WII_IRQ_PI_DSP);
   } else {
      wii_irq_clear(dsp->irq, WII_IRQ_PI_DSP);
   }
}

/* Put the oldest ready mail in the DSP-to-CPU mailbox, if it is empty. */
static void
deliver(wii_dsp *dsp)
{
   if ((dsp->regs[REG_TO_CPU_H] & 0x8000u) || dsp->mail_count == 0 ||
       dsp->mails[0].ready > now(dsp)) {
      return;
   }
   const wii_dsp_mail mail = dsp->mails[0];
   memmove(&dsp->mails[0], &dsp->mails[1], (dsp->mail_count - 1u) * sizeof(dsp->mails[0]));
   dsp->mail_count--;

   dsp->regs[REG_TO_CPU_H] = (uint16_t) (0x8000u | (mail.mail >> 16));
   dsp->regs[REG_TO_CPU_L] = (uint16_t) mail.mail;
   if (mail.interrupt) {
      dsp->regs[REG_CSR] |= CSR_DSPINT;
      update_irq(dsp);
   }
}

static void
push_mail(wii_dsp *dsp, uint32_t mail, bool interrupt, uint64_t delay)
{
   if (dsp->mail_count < WII_DSP_MAILS) {
      dsp->mails[dsp->mail_count].mail = mail;
      dsp->mails[dsp->mail_count].interrupt = interrupt;
      dsp->mails[dsp->mail_count].ready = now(dsp) + delay;
      dsp->mail_count++;
   }
   deliver(dsp);
}

static uint32_t
audio_rate(const wii_dsp *dsp)
{
   return dsp->ai_control && !(*dsp->ai_control & AICR_RATE) ? 48000u : 32000u;
}

/* Ticks one audio DMA block lasts: 32 bytes are 8 stereo samples. */
static uint64_t
audio_block_ticks(const wii_dsp *dsp)
{
   const uint64_t blocks = dsp->regs[REG_AUDIO_DMA_LENGTH] & 0x7FFFu;
   const uint64_t ticks = blocks * 8u * TB_HZ / audio_rate(dsp);
   return ticks ? ticks : 1u;
}

/* A block starts: AIDINT tells the guest to queue the next one. */
static void
audio_block_start(wii_dsp *dsp, uint64_t start)
{
   dsp->audio_block_end = start + audio_block_ticks(dsp);
   const uint32_t bytes = (dsp->regs[REG_AUDIO_DMA_LENGTH] & 0x7FFFu) * 32u;
   if (dsp->audio_sink && bytes > 0) {
      const uint32_t address = ((uint32_t) (dsp->regs[REG_AUDIO_DMA_H] & 0x1FFFu) << 16) |
                               (dsp->regs[REG_AUDIO_DMA_L] & 0xFFE0u);
      dsp->audio_sink(dsp->audio_sink_ctx, address, bytes, audio_rate(dsp));
   }
   dsp->regs[REG_CSR] |= CSR_AIDINT;
   update_irq(dsp);
}

static void
write_audio_dma_length(wii_dsp *dsp, uint16_t value)
{
   const bool was_running = dsp->audio_dma;

   dsp->regs[REG_AUDIO_DMA_LENGTH] = value;
   dsp->audio_dma = (value & 0x8000u) != 0;
   if (dsp->audio_dma && !was_running) {
      audio_block_start(dsp, now(dsp));
   }
}

static void
enter_rom(wii_dsp *dsp)
{
   dsp->program = WII_DSP_ROM;
   dsp->rom_parameter = 0;
   dsp->ax_next_is_list = false;
   wii_ax_reset(&dsp->ax);
}

/* Dolphin's Ector hash identifies the uploaded microcode. */
static uint32_t
ector_crc(wii_memory *memory, uint32_t address, uint32_t length)
{
   uint32_t crc = 0;
   for (uint32_t i = 0; i < length; i++) {
      uint32_t byte = 0;
      if (!wii_mem_read(memory, address + i, 1, &byte)) {
         return 0;
      }
      crc ^= byte;
      crc = (crc << 3) | (crc >> 29);
   }
   return crc;
}

static bool
wii_ax_ucode(uint32_t crc)
{
   switch (crc) {
   /* GameCube AX ucodes, including Metroid Prime Trilogy's Wii port. */
   case 0x3ad3b7acu:
   case 0x3daf59b9u:
   case 0x4e8a8b21u:
   case 0x07f88145u:
   case 0xe2136399u:
   case 0x3389a79eu:
      return false;
   default:
      return true;
   }
}

static void
rom_mail(wii_dsp *dsp, uint32_t mail)
{
   if (dsp->rom_parameter == 0) {
      if ((mail & 0xFFFF0000u) == ROM_UPLOAD) {
         dsp->rom_parameter = mail;
      }
      return;
   }

   const uint32_t parameter = dsp->rom_parameter;
   dsp->rom_parameter = 0;
   switch (parameter) {
   case ROM_ADDRESS:
      dsp->rom_address = mail;
      break;
   case ROM_LENGTH:
      dsp->rom_length = mail;
      break;
   case ROM_IMEM:
   case ROM_DMEM:
      break;
   case ROM_BOOT:
      dsp->ucode_crc = dsp->memory ? ector_crc(dsp->memory, dsp->rom_address, dsp->rom_length) : 0;
      if (wii_dsp_mixer_identify(&dsp->mixer, dsp->memory, dsp->rom_address,
                                 dsp->rom_length)) {
         dsp->program = WII_DSP_MIXER;
         push_mail(dsp, MIXER_INIT, true, 0);
         break;
      }
      wii_ax_set_crc(&dsp->ax, dsp->ucode_crc, wii_ax_ucode(dsp->ucode_crc));
      wii_ax_reset(&dsp->ax);
      dsp->program = WII_DSP_AX;
      dsp->ax_next_is_list = false;
      push_mail(dsp, AX_INIT, true, 0);
      break;
   default:
      break;
   }
}

static void
ax_mail(wii_dsp *dsp, uint32_t mail)
{
   if (dsp->ax_next_is_list) {
      dsp->ax_next_is_list = false;
      if (wii_ax_run(&dsp->ax, dsp->memory, mail, dsp->ax_cmdlist_words)) {
         push_mail(dsp, AX_SYNC, true, 0);
      }
      push_mail(dsp, AX_YIELD, true, WII_DSP_YIELD_DELAY);
   } else if (mail == AX_RESUME) {
      push_mail(dsp, AX_RESUMED, true, 0);
   } else if (mail == AX_RESET) {
      enter_rom(dsp);
      push_mail(dsp, ROM_GREETING, false, 0);
   } else if ((mail & 0xFFFF0000u) == AX_LIST) {
      dsp->ax_next_is_list = true;
      dsp->ax_cmdlist_words = mail & 0xFFFFu;
   }
}

static void
mixer_mail(wii_dsp *dsp, uint32_t mail)
{
   if (mail == AX_RESET && !dsp->mixer.address_next) {
      enter_rom(dsp);
      push_mail(dsp, ROM_GREETING, false, 0);
      return;
   }
   switch (wii_dsp_mixer_mail(&dsp->mixer, dsp->memory, mail)) {
   case WII_DSP_MIXER_DONE:
      push_mail(dsp, MIXER_DONE, true, WII_DSP_MIXER_DELAY);
      break;
   case WII_DSP_MIXER_ENDED:
      push_mail(dsp, MIXER_ENDED, true, 0);
      break;
   default:
      break;
   }
}

/* The DSP takes a mail from the CPU as soon as its low half is written. */
static void
mail_to_dsp(wii_dsp *dsp)
{
   const uint32_t mail = ((uint32_t) dsp->regs[REG_TO_DSP_H] << 16) | dsp->regs[REG_TO_DSP_L];

   dsp->regs[REG_TO_DSP_H] &= 0x7FFFu;
   if (dsp->program == WII_DSP_ROM) {
      rom_mail(dsp, mail);
   } else if (dsp->program == WII_DSP_AX) {
      ax_mail(dsp, mail);
   } else if (dsp->program == WII_DSP_MIXER) {
      mixer_mail(dsp, mail);
   }
}

static void
write_csr(wii_dsp *dsp, uint16_t value)
{
   const uint16_t old = dsp->regs[REG_CSR];
   const bool was_halted = dsp->halted;

   dsp->regs[REG_CSR] = (uint16_t) ((value & ~(CSR_W1C | WII_DSP_CSR_RESET)) |
                                    (old & CSR_W1C & ~value));
   dsp->halted = (value & CSR_HALT) != 0;
   if (value & WII_DSP_CSR_RESET) {
      enter_rom(dsp);
      dsp->mail_count = 0;
      dsp->audio_dma = false;
      dsp->regs[REG_AUDIO_DMA_LENGTH] = 0;
      dsp->regs[REG_TO_CPU_H] &= 0x7FFFu;
      dsp->ucode_crc = 0;
      dsp->rom_address = 0;
      dsp->rom_length = 0;
   } else if ((old & CSR_DSPINIT) && !(value & CSR_DSPINIT)) {
      dsp->program = WII_DSP_INIT;
   }
   if (dsp->halted) {
      dsp->halt_seen = true;
   } else if (was_halted && dsp->halt_seen) {
      /* The released DSP starts its program, which greets the CPU. */
      if (dsp->program == WII_DSP_ROM) {
         push_mail(dsp, ROM_GREETING, false, 0);
      } else if (dsp->program == WII_DSP_INIT) {
         push_mail(dsp, INIT_GREETING, false, 0);
      }
   }
   update_irq(dsp);
}

static uint16_t
read_register(wii_dsp *dsp, unsigned index)
{
   uint16_t value = dsp->regs[index];

   if (index == REG_CSR) {
      value |= WII_DSP_CSR_ARINT;
   } else if (index == REG_TO_CPU_L && (dsp->regs[REG_TO_CPU_H] & 0x8000u)) {
      /* Reading the low half takes the mail; the next one may follow. */
      dsp->regs[REG_TO_CPU_H] &= 0x7FFFu;
      deliver(dsp);
   }
   return value;
}

static void
write_register(wii_dsp *dsp, unsigned index, uint16_t value)
{
   if (index == REG_CSR) {
      write_csr(dsp, value);
   } else if (index == REG_TO_DSP_L) {
      dsp->regs[index] = value;
      mail_to_dsp(dsp);
   } else if (index == REG_AUDIO_DMA_LENGTH) {
      write_audio_dma_length(dsp, value);
   } else if (index == REG_TO_CPU_H || index == REG_TO_CPU_L) {
      /* The DSP's mailbox is read-only to the CPU. */
   } else {
      dsp->regs[index] = value;
   }
}

void
wii_dsp_init(wii_dsp *dsp)
{
   if (dsp) {
      memset(dsp, 0, sizeof(*dsp));
      wii_ax_init(&dsp->ax);
   }
}

void
wii_dsp_attach_memory(wii_dsp *dsp, wii_memory *memory)
{
   if (dsp) {
      dsp->memory = memory;
   }
}

void
wii_dsp_attach(wii_dsp *dsp, wii_irq *irq, const uint64_t *tb)
{
   if (dsp) {
      dsp->irq = irq;
      dsp->tb = tb;
   }
}

void
wii_dsp_attach_ai(wii_dsp *dsp, const uint32_t *ai_control)
{
   if (dsp) {
      dsp->ai_control = ai_control;
   }
}

void
wii_dsp_set_audio_sink(wii_dsp *dsp, wii_dsp_audio_fn sink, void *ctx)
{
   if (dsp) {
      dsp->audio_sink = sink;
      dsp->audio_sink_ctx = ctx;
   }
}

uint64_t
wii_dsp_next_event(const wii_dsp *dsp)
{
   uint64_t next = UINT64_MAX;
   if (!dsp) {
      return next;
   }
   /* A mail behind one the CPU has not read waits for the CPU, not for time. */
   if (dsp->mail_count > 0 && !(dsp->regs[REG_TO_CPU_H] & 0x8000u)) {
      next = dsp->mails[0].ready;
   }
   if (dsp->audio_dma && dsp->audio_block_end < next) {
      next = dsp->audio_block_end;
   }
   return next;
}

void
wii_dsp_tick(wii_dsp *dsp)
{
   if (!dsp) {
      return;
   }
   if (dsp->mail_count > 0) {
      deliver(dsp);
   }
   if (dsp->audio_dma && now(dsp) >= dsp->audio_block_end) {
      /* After a timebase jump, start from now rather than replay blocks. */
      const uint64_t t = now(dsp);
      audio_block_start(dsp, t - dsp->audio_block_end > audio_block_ticks(dsp)
                                ? t
                                : dsp->audio_block_end);
   }
}

bool
wii_dsp_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value)
{
   wii_dsp *dsp = ctx;
   uint32_t offset;

   if (!dsp || !value ||
       address < WII_DSP_BASE ||
       address + size > WII_DSP_BASE + WII_DSP_SIZE ||
       (size != 2 && size != 4)) {
      return false;
   }

   offset = address - WII_DSP_BASE;
   if ((offset & 1u) != 0) {
      return false;
   }

   const unsigned index = offset / 2u;

   if (size == 2) {
      if (write) {
         write_register(dsp, index, (uint16_t) *value);
      } else {
         *value = read_register(dsp, index);
      }
      return true;
   }

   if (index + 1 >= WII_DSP_SIZE / 2) {
      return false;
   }

   if (write) {
      write_register(dsp, index, (uint16_t) (*value >> 16));
      write_register(dsp, index + 1u, (uint16_t) *value);
   } else {
      const uint16_t high = read_register(dsp, index);
      *value = ((uint32_t) high << 16) | read_register(dsp, index + 1u);
   }
   return true;
}
