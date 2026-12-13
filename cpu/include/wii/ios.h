/**
 * @file ios.h
 * @brief Minimal asynchronous IPC/IOS front-end.
 *
 * @defgroup wii_ios IOS IPC
 * @{
 *
 * The guest sees the Wii IPC registers at 0xCD000000 (libogc) and the alternate
 * 0xCD800000 alias. Phase 3A implements the mailbox and enough of `/dev/es` to
 * open and close it; other commands return -4 for now.
 *
 * The X1 write decodes and acknowledges a request. ::wii_ios_tick publishes the
 * reply and raises its IRQ at the next CPU safe point.
 */

#pragma once

#include "wii/dsp.h"
#include "wii/irq.h"
#include "wii/memory.h"
#include "wii/wpad.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Primary IPC register base used by libogc and Wii software. */
#define WII_IPC_BASE     0xCD000000u
/** @brief Alternate IPC register alias. */
#define WII_IPC_ALT_BASE 0xCD800000u

/** @brief Internal vIOS probe ioctl: read one WPAD slot.
 *
 * The low byte is the operation and bits 8-15 select the slot. The output
 * buffer must be at least 32 bytes; see wii_wpad_wire_report() in ios.c. This
 * is a host/VM test transport, not a claim about the retail IOS WPAD ABI. */
#define WII_WPAD_IOCTL_READ 0x01u
#define WII_WPAD_IOCTL_SLOT_SHIFT 8u

/** @brief IPC mailbox state. */
typedef struct wii_ios
{
   /** Guest address space; not owned. */
   wii_memory *memory;
   /** Last value written to HW_IPC_PPCMSG. */
   uint32_t ppcmsg;
   /** HW_IPC_PPCCTRL flags. */
   uint32_t ppcctrl;
   /** Last value written to HW_IPC_ARMMSG. */
   uint32_t armmsg;
   /** HW_IPC_ARMCTRL flags. */
   uint32_t armctrl;
   /** Next file descriptor to hand out. */
   int next_fd;
   /** Number of requests handled. */
   uint32_t request_count;
   /** Last opened path, for diagnostics. */
   char last_path[64];
   /** Optional interrupt controller. */
   wii_irq *irq;
   /** Optional DSP register model. */
   wii_dsp *dsp;
   /** Optional WPAD input model, exposed through the vIOS probe path. */
   wii_wpad *wpad;
   /** Descriptor returned for /dev/wpad, or -1 when not open. */
   int wpad_fd;
   /** Optional hook for other Broadway registers (GX capture), or NULL. */
   wii_mmio_fn broadway;
   /** Context for @ref broadway. */
   void *broadway_ctx;
   /** True when a reply is waiting to be published. */
   bool completion_pending;
   /** Request address captured when the completion was queued. */
   uint32_t completion_request;
   /** True when IOS needs to deliver the mailbox-acknowledge interrupt. */
   bool ack_pending;
   /** True while the guest is inside an interrupt handler. */
   bool irq_active;
   /** True when the current completion IRQ has not been acknowledged. */
   bool completion_latched;
} wii_ios;

/**
 * @brief Initialise the IPC model and attach it to a memory object.
 *
 * Sets `memory->mmio` and `memory->mmio_ctx`; the memory object must outlive the
 * IOS object.
 *
 * @param ios    IPC state to initialise.
 * @param memory Guest address space.
 *
 * @return true on success.
 */
bool
wii_ios_init(wii_ios *ios, wii_memory *memory);

/**
 * @brief Attach an interrupt controller.
 *
 * When set, a completed request raises `WII_IRQ_PI_ACR`. The IRQ registers are
 * also handled by the IOS MMIO hook so one memory hook covers both blocks.
 */
void
wii_ios_attach_irq(wii_ios *ios, wii_irq *irq);

/** @brief Attach a DSP register model, handled through the IOS MMIO hook. */
void
wii_ios_attach_dsp(wii_ios *ios, wii_dsp *dsp);

/**
 * @brief Attach the host-side Wii Remote input model.
 *
 * The model is exposed through the internal `/dev/wpad` vIOS probe. Guest
 * code can open the path and issue ::WII_WPAD_IOCTL_READ to copy one report
 * into guest memory.
 */
void
wii_ios_attach_wpad(wii_ios *ios, wii_wpad *wpad);

/**
 * @brief Publish a completed reply.
 *
 * Called at a safe point (CPU tick). Writes ARMMSG, sets the reply bits and
 * raises the IPC IRQ if one is attached.
 */
void
wii_ios_tick(wii_ios *ios);

/**
 * @brief Tell the mailbox whether the guest is currently in an IRQ handler.
 *
 * Completions are held until the handler returns, matching hardware latency
 * and preventing the handler's final acknowledge write from clearing the next
 * interrupt before it is delivered.
 */
void
wii_ios_set_irq_active(wii_ios *ios, bool active);

/**
 * @brief Attach an extra hook for Broadway registers the CPU core does not model.
 *
 * The hook is consulted before the IPC, IRQ and DSP handlers for accesses in
 * the Broadway window (0xCC000000-0xCC007FFF). It lets the GX capture layer
 * own the command processor and write-gather pipe without the CPU core knowing
 * about GX.
 *
 * @param ios  Mailbox state.
 * @param hook Hook matching the ::wii_mmio_fn signature, or NULL to detach.
 * @param ctx  Context passed to @p hook.
 */
void
wii_ios_attach_broadway(wii_ios *ios, wii_mmio_fn hook, void *ctx);

/**
 * @brief MMIO hook for the IPC registers.
 *
 * Matches the ::wii_mmio_fn signature.
 *
 * @param ctx     Pointer to ::wii_ios.
 * @param address Guest address.
 * @param size    Access size.
 * @param write   True for a write.
 * @param value   Value to read/write.
 *
 * @return true if the access was an IPC register access.
 */
bool
wii_ios_mmio(void *ctx, uint32_t address, unsigned size, bool write, uint32_t *value);

#ifdef __cplusplus
}
#endif

/** @} */
