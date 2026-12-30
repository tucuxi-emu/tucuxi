/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file ios.h
 * @brief Minimal asynchronous IPC/IOS front-end.
 *
 * @defgroup wii_ios IOS IPC
 * @{
 *
 * The guest sees the Wii IPC registers at 0xCD000000 (libogc) and the alternate
 * 0xCD800000 alias. It serves basic `/dev/es` ioctlvs, the Bluetooth dongle,
 * an internal `/dev/wpad` probe, `/dev/di` disc commands (with a disc image
 * attached, ::wii_ios_attach_di), the `/dev/net` front end (with a network
 * attached, ::wii_ios_attach_net), the front SD slot `/dev/sdio/slot0`
 * (with a card attached, ::wii_ios_attach_sd) and, with a NAND attached
 * (::wii_ios_attach_nand), `/dev/fs` and NAND files. Unsupported commands
 * return -4.
 *
 * The X1 write decodes and acknowledges a request. Most requests complete
 * immediately; device reads that wait for data (the Bluetooth dongle's event
 * and ACL endpoints) are deferred and complete later. Completed requests join
 * a reply queue, and ::wii_ios_tick publishes the one due first at the next CPU
 * safe point once the guest has consumed the previous reply and, with a
 * timebase attached (::wii_ios_attach_timebase), ::WII_IOS_REPLY_LATENCY
 * after the request completed.
 */

#pragma once

#include "wii/bt.h"
#include "wii/di.h"
#include "wii/dsp.h"
#include "wii/ai.h"
#include "wii/si.h"
#include "wii/vi.h"
#include "wii/irq.h"
#include "wii/memory.h"
#include "wii/nand.h"
#include "wii/net.h"
#include "wii/sd.h"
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

/** @brief IOS path of the Wii's internal Bluetooth dongle (USB OH1). */
#define WII_IOS_BT_PATH "/dev/usb/oh1/57e/305"

/** @brief Completed requests waiting to be published to the guest. */
#define WII_IOS_REPLY_QUEUE 32u

/** @brief Socket requests vIOS can hold while their blocking socket waits. */
#define WII_IOS_NET_WAITS 16u

/** @brief Timebase ticks between retries of held socket requests (1 ms). */
#define WII_IOS_NET_RETRY (WII_VI_TB_HZ / 1000u)

/**
 * @brief Timebase ticks from completing a request to publishing its reply
 * (20 us).
 *
 * IOS runs on the Starlet, so a reply never arrives at once. Guests rely on
 * that: libogc's net_init() starts nine asynchronous requests and then
 * sleeps on the queue their final callback wakes, and with instant replies
 * the callback ran first and the guest slept for ever.
 */
#define WII_IOS_REPLY_LATENCY (WII_VI_TB_HZ / 50000u)

/** @brief Reads one Bluetooth endpoint can hold open at a time. */
#define WII_IOS_BT_READS 4u

/** @brief Descriptors of `/dev/fs` and NAND files that can be open at once:
 *  every NAND file slot plus room for several `/dev/fs` opens. */
#define WII_IOS_FS_HANDLES (WII_NAND_MAX_FILES + 16u)

/** @brief What an FS descriptor refers to. */
typedef enum wii_ios_fs_kind
{
   WII_IOS_FS_FREE = 0,
   /** `/dev/fs`, which takes the filesystem ioctls. */
   WII_IOS_FS_DEVICE,
   /** A NAND file, which takes read, write, seek and GetFileStats. */
   WII_IOS_FS_FILE
} wii_ios_fs_kind;

/** @brief An open `/dev/fs` or NAND file descriptor. */
typedef struct wii_ios_fs_handle
{
   wii_ios_fs_kind kind;
   /** Descriptor the guest holds. */
   uint32_t fd;
   /** NAND file slot, for ::WII_IOS_FS_FILE. */
   int file;
} wii_ios_fs_handle;

/** @brief A USB read waiting for data from the Bluetooth controller. */
typedef struct wii_ios_usb_read
{
   /** Physical address of the IPC request (completed with the byte count). */
   uint32_t request;
   /** Guest address of the transfer buffer. */
   uint32_t buffer;
   /** Size of the transfer buffer. */
   uint32_t capacity;
} wii_ios_usb_read;

/** @brief Reads pending on one USB endpoint, oldest first. */
typedef struct wii_ios_usb_endpoint
{
   wii_ios_usb_read reads[WII_IOS_BT_READS];
   unsigned count;
} wii_ios_usb_endpoint;

/**
 * @brief A request that was answered: its eight words (command, result,
 *        descriptor, then what the command has) and the result.
 */
typedef void (*wii_ios_request_fn)(void *ctx, const uint32_t words[8], int32_t result);

/** @brief ES content descriptors open at once (ES_OpenContent). */
#define WII_IOS_ES_CONTENTS 16u

/** @brief Title ID the guest runs as until ::wii_ios_set_title: the System Menu. */
#define WII_IOS_DEFAULT_TITLE 0x0000000100000002ull

/** @name /dev/stm/eventhook events (WiiBrew "/dev/stm/eventhook")
 *  @{ */
#define WII_STM_EVENT_RESET 0x00020000u /**< Reset button pressed. */
#define WII_STM_EVENT_POWER 0x00000800u /**< Power button pressed. */
/** @} */

/** @brief An open ES content: a NAND file read on the guest's behalf. */
typedef struct wii_ios_es_content
{
   /** NAND file slot, or -1 when the descriptor is free. */
   int file;
   /** The `/dev/es` descriptor that opened it; closing that closes it. */
   uint32_t owner;
} wii_ios_es_content;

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
   /** Told about each answered request, or NULL (wii_ios_set_request_fn()). */
   wii_ios_request_fn request_fn;
   void *request_ctx;
   /** Number of requests handled. */
   uint32_t request_count;
   /** Last opened path, for diagnostics. */
   char last_path[64];
   /** Optional interrupt controller. */
   wii_irq *irq;
   /** Optional DSP register model. */
   wii_dsp *dsp;
   /** Optional serial interface (controller ports). */
   wii_si *si;
   /** Optional audio interface placeholder. */
   wii_ai *ai;
   /** Optional video interface (and the GPIO block its encoder uses). */
   wii_vi *vi;
   /** Optional WPAD input model, exposed through the vIOS probe path. */
   wii_wpad *wpad;
   /** Descriptor returned for /dev/wpad, or -1 when not open. */
   int wpad_fd;
   /** Optional host-backed network behind `/dev/net/ip/top`; not owned. */
   wii_net *net;
   /** Descriptor returned for `/dev/net/ip/top`, or -1 when not open. */
   int net_fd;
   /** Descriptor returned for `/dev/net/ncd/manage`, or -1 when not open. */
   int net_manage_fd;
   /** Descriptor returned for `/dev/net/kd/request`, or -1 when not open. */
   int net_kd_fd;
   /** Optional card in the front SD slot; not owned. */
   wii_sd *sd;
   /** Descriptor returned for `/dev/sdio/slot0`, or -1 when not open. */
   int sdio_fd;
   /** SD host controller registers (SDHCI layout), as the guest wrote them. */
   uint8_t sdio_hcr[0x100];
   /** The next SD command is an application command (CMD55 came first). */
   bool sdio_app_cmd;
   /** Optional hook for other Broadway registers (GX capture), or NULL. */
   wii_mmio_fn broadway;
   /** Context for @ref broadway. */
   void *broadway_ctx;
   /** Optional emulated Bluetooth controller behind ::WII_IOS_BT_PATH. */
   wii_bt *bt;
   /** Descriptor returned for ::WII_IOS_BT_PATH, or -1 when not open. */
   int bt_fd;
   /** Interrupt-endpoint (0x81, HCI event) reads waiting for data. */
   wii_ios_usb_endpoint bt_event_reads;
   /** Bulk-endpoint (0x82, ACL in) reads waiting for data. */
   wii_ios_usb_endpoint bt_acl_reads;
   /** Optional disc image behind `/dev/di`; not owned. */
   wii_di *di;
   /** Descriptor returned for `/dev/di`, or -1 when not open. */
   int di_fd;
   /** Descriptor returned for `/dev/stm/immediate`, or -1 when not open. */
   int stm_immediate_fd;
   /** Descriptor returned for `/dev/stm/eventhook`, or -1 when not open. */
   int stm_eventhook_fd;
   /** Physical address of the event-hook request waiting for an event, or 0. */
   uint32_t stm_hook_request;
   /** Its output buffer (guest address) and length. */
   uint32_t stm_hook_output;
   uint32_t stm_hook_output_length;
   /** Optional NAND behind `/dev/fs` and file paths; not owned. */
   wii_nand *nand;
   /** Open `/dev/fs` and NAND file descriptors (used when @ref nand is set). */
   wii_ios_fs_handle fs_handles[WII_IOS_FS_HANDLES];
   /** The title the guest runs as: ES_GetTitleId reports it and
    *  ES_OpenContent reads its installed contents. */
   uint64_t title_id;
   /** The ticket of a title started from a disc; the NAND has none for it. */
   uint8_t disc_ticket[WII_DISC_TICKET_SIZE];
   bool have_disc_ticket;
   /** ES content descriptors, by number. */
   wii_ios_es_content es_contents[WII_IOS_ES_CONTENTS];
   /** Physical request addresses whose replies are waiting to be published, in
    *  the order they are due in. */
   uint32_t replies[WII_IOS_REPLY_QUEUE];
   /** Timebase at which each queued reply may be published. */
   uint64_t reply_due[WII_IOS_REPLY_QUEUE];
   /** The CPU's timebase; not owned, may be NULL (replies are then at once). */
   const uint64_t *tb;
   /** Ticks the request being handled takes beyond ::WII_IOS_REPLY_LATENCY. */
   uint64_t request_ticks;
   /** Index of the queued reply that is due first. */
   unsigned reply_head;
   /** Number of queued replies. */
   unsigned reply_count;
   /** Physical addresses of socket requests held until their blocking
    *  socket is ready, oldest first. */
   uint32_t net_waits[WII_IOS_NET_WAITS];
   /** Number of held socket requests. */
   unsigned net_wait_count;
   /** Timebase at which held socket requests are next retried. */
   uint64_t net_retry_due;
   /** Replies dropped because the queue was full; non-zero means a hang. */
   uint32_t reply_overflow;
   /** True from publishing a reply until the guest acknowledges it (Y1). */
   bool reply_unread;
   /** Mailbox-acknowledge interrupts (Y2) still owed to the guest. A count,
    *  because a guest can be owed two at once: one after a reply handshake,
    *  plus one for a deferred request it sent from that reply's callback. */
   unsigned ack_pending;
   /** An acknowledgement (Y2) is posted and the guest has not cleared it. */
   bool ack_unread;
   /** The value the guest last wrote to PPCCTRL: Y1 there means it has just
    *  accepted a reply. */
   uint32_t ppcctrl_written;
   /** True while the guest is inside an interrupt handler. */
   bool irq_active;
   /** True when the current completion IRQ has not been acknowledged. */
   bool completion_latched;
   /** Tick gate (wii_ios_tick_if_due): a guest or host action since the
    *  last tick that ran may have given it something to do. */
   bool tick_touched;
   /** Timebase of the last tick the gate ran. */
   uint64_t tick_last;
   /** Ticks of the timebase after @ref tick_last at which the gate runs the
    *  next one: the distance to the next device deadline, capped. */
   uint64_t tick_span;
   /** Times the gate was asked, and times it ran the tick. */
   uint64_t tick_checks;
   uint64_t tick_runs;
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

/** @brief Have @p fn told about each request, for a log; NULL to stop. */
void
wii_ios_set_request_fn(wii_ios *ios, wii_ios_request_fn fn, void *ctx);

/**
 * @brief Set the title the guest runs as.
 *
 * ES_GetTitleId reports it, and ES_OpenContent opens the contents of its
 * installed copy in the attached NAND (`/title/<hi>/<lo>/content/title.tmd`
 * and the files it lists, shared ones through `/shared1/content.map`).
 * The default is ::WII_IOS_DEFAULT_TITLE.
 */
void
wii_ios_set_title(wii_ios *ios, uint64_t title_id);

/**
 * @brief Run as the title of the disc's open partition.
 *
 * As IOS does when a partition is opened, this also gives the title its
 * folders on the NAND, where it keeps its saves, and its TMD.
 *
 * @return false without a partition, or if the NAND cannot be written.
 */
bool
wii_ios_set_disc_title(wii_ios *ios);

/**
 * @brief The IOS that the disc's open partition asks for.
 *
 * @p revision is as for wii_ios_title_ios(). @return false without a partition.
 */
bool
wii_ios_disc_ios(wii_ios *ios, uint32_t *number, uint16_t *revision);

/**
 * @brief The IOS the running title is launched under.
 *
 * @p number is the IOS named by the system version in the title's TMD
 * (`00000001-<number>`). @p revision is that IOS's title version from its
 * own installed TMD. When it is not installed, it is the latest revision
 * Nintendo shipped (WiiBrew's IOS history; the vWii one for IOS55), as a
 * console would have, or 0 for an IOS not in that list.
 *
 * @return false without a NAND, a readable TMD or an IOS system version.
 */
bool
wii_ios_title_ios(wii_ios *ios, uint32_t *number, uint16_t *revision);

/**
 * @brief Deliver a power or reset button event to the guest.
 *
 * Completes the request waiting on `/dev/stm/eventhook` (the SDK keeps one
 * there from startup) with @p event (::WII_STM_EVENT_RESET or
 * ::WII_STM_EVENT_POWER) in its output buffer.
 *
 * @return true if a hook was waiting.
 */
bool
wii_ios_stm_event(wii_ios *ios, uint32_t event);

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

/** @brief Attach the serial interface behind 0xCD006400. */
void
wii_ios_attach_si(wii_ios *ios, wii_si *si);

/** @brief Attach the audio interface behind 0xCD006C00. */
void
wii_ios_attach_ai(wii_ios *ios, wii_ai *ai);

/**
 * @brief Attach the video interface, handled through the IOS MMIO hook.
 *
 * Covers the VI registers and the Hollywood GPIO block; wii_ios_tick()
 * ticks it.
 */
void
wii_ios_attach_vi(wii_ios *ios, wii_vi *vi);

/**
 * @brief Attach the CPU's timebase (`&cpu->tb`), which delays each reply by
 * ::WII_IOS_REPLY_LATENCY. Without it replies are published at once.
 */
void
wii_ios_attach_timebase(wii_ios *ios, const uint64_t *tb);

/**
 * @brief Timebase of the next device event: the earliest of the oldest
 * queued reply and the next display interrupt; UINT64_MAX for none.
 *
 * Matches the idle hook of wii_cpu_set_idle(), with the wii_ios as @p ctx.
 */
uint64_t
wii_ios_next_event(void *ctx);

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
 * @brief Attach the host-backed network and its `/dev/net` devices.
 *
 * While attached and available, IOS_Open accepts `/dev/net/ip/top`
 * (`IOCTL_SO_*` socket calls), `/dev/net/ncd/manage` (link status and MAC
 * address) and `/dev/net/kd/request` (NWC24 startup). The subset is what
 * libogc's `net_init()` and `if_config()` need, plus TCP and UDP sockets.
 * Closing the top descriptor closes every guest socket.
 *
 * @param ios Mailbox state.
 * @param net Initialised network model, or NULL to detach; must outlive
 *            @p ios.
 */
void
wii_ios_attach_net(wii_ios *ios, wii_net *net);

/**
 * @brief Put a card in the front SD slot (`/dev/sdio/slot0`).
 *
 * The slot reports a high-capacity card IOS has already initialised, as on a
 * console that booted with a card in, so libogc takes its short start-up
 * path; reads and writes are 512-byte sectors.
 *
 * @param sd Card from wii_sd_open(), or NULL for an empty slot; must outlive
 *           @p ios.
 */
void
wii_ios_attach_sd(wii_ios *ios, wii_sd *sd);

/**
 * @brief Attach the emulated Bluetooth controller.
 *
 * The controller is exposed as the USB device ::WII_IOS_BT_PATH, speaking
 * the USB V0 ioctls libogc's libbte and the Nintendo SDK use: HCI commands
 * as control messages, HCI events on interrupt endpoint 0x81, ACL data on
 * bulk endpoints 0x02 (out) and 0x82 (in). Reads wait until the controller
 * has data.
 */
void
wii_ios_attach_bt(wii_ios *ios, wii_bt *bt);

/**
 * @brief Attach a disc image, served through `/dev/di`.
 *
 * With an image, `/dev/di` answers the commands in #wii_di_command: Inquiry,
 * ReadDiskID, Read, UnencryptedRead (system area only), Seek, Reset,
 * GetCoverStatus, GetLength and RequestError, plus a successful
 * ClosePartition. Opening a partition (`IOCTL 0x8B`) is not modelled and
 * returns a security error, so encrypted partition data cannot be read yet.
 * One descriptor can be open at a time, like the Bluetooth dongle.
 * Without an image, `/dev/di` still opens but its ioctls fail with -4.
 *
 * @param ios Mailbox state.
 * @param di  Initialised disc image, or NULL to detach; must outlive @p ios.
 */
void
wii_ios_attach_di(wii_ios *ios, wii_di *di);

/**
 * @brief Attach the NAND filesystem.
 *
 * With a NAND, `/dev/fs` takes the ISFS ioctls (CreateDir, ReadDir,
 * GetAttr, SetAttr, Delete, Rename, CreateFile, GetStats, GetUsage,
 * GetFileStats), and IOS_Open of any path outside `/dev/` opens a NAND file
 * for IOS_Read, IOS_Write and IOS_Seek. Results are IOS FS codes
 * (`WII_FS_E*`). Without one, `/dev/fs` opens but its ioctls fail with -4
 * and other paths return -6, as before.
 *
 * @param ios  Mailbox state.
 * @param nand Initialised NAND, or NULL to detach; must outlive @p ios.
 */
void
wii_ios_attach_nand(wii_ios *ios, wii_nand *nand);

/**
 * @brief Publish a completed reply.
 *
 * Called at a safe point (CPU tick). Completes device reads whose data has
 * arrived, then, if the guest has acknowledged the previous reply, publishes
 * the queued one due first: writes ARMMSG, sets the reply bits and raises the
 * IPC IRQ if one is attached.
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

/** @brief The longest the tick gate goes without running the tick: 100 us of
 * guest time (at most 48,600 instructions). Only a safety net: every known
 * source of work has its own trigger (see wii_ios_tick_deadline). */
#define WII_IOS_TICK_MAX_SPAN (WII_VI_TB_HZ / 10000u)

/**
 * @brief Timebase from which wii_ios_tick() has something to do, given the
 *        state it is in now.
 *
 * Covers the display interrupts, DSP mail and audio DMA, held socket
 * requests, owed acknowledgements, queued replies and the Bluetooth
 * controller and remote. Guest accesses to device registers, a change of
 * wii_ios_set_irq_active() and host input are not part of it: they make the
 * gate run the tick on their own.
 *
 * @return 0 for at once, UINT64_MAX for nothing scheduled.
 */
uint64_t
wii_ios_tick_deadline(const wii_ios *ios);

/** @brief Note a host event (new input, say) that the next tick must see. */
static inline void
wii_ios_tick_touch(wii_ios *ios)
{
   ios->tick_touched = true;
}

/**
 * @brief Whether a tick could do anything now.
 *
 * @param ios        Mailbox state.
 * @param irq_active As for wii_ios_set_irq_active().
 */
static inline bool
wii_ios_tick_due(const wii_ios *ios, bool irq_active)
{
   /* One unsigned compare for the deadline and the cap; a timebase the
    * guest set backwards wraps around and counts as due. */
   return ios->tick_touched || irq_active != ios->irq_active || !ios->tb ||
          *ios->tb - ios->tick_last >= ios->tick_span;
}

/** @brief wii_ios_set_irq_active() and wii_ios_tick(), then schedule the next
 * one. Use wii_ios_tick_if_due(). */
void
wii_ios_tick_scheduled(wii_ios *ios, bool irq_active);

/**
 * @brief The device tick, run only when it can matter.
 *
 * Equivalent to wii_ios_set_irq_active() followed by wii_ios_tick() on every
 * call: a skipped call is one that would have changed nothing. Do not mix it
 * with direct wii_ios_tick() calls that change what is scheduled without a
 * wii_ios_tick_touch().
 */
static inline void
wii_ios_tick_if_due(wii_ios *ios, bool irq_active)
{
   ios->tick_checks++;
   if (wii_ios_tick_due(ios, irq_active)) {
      wii_ios_tick_scheduled(ios, irq_active);
   }
}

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
