/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A made-up channel for host tests: a banner with an icon of one picture that
 * an animation moves. Nothing in it comes from a real channel. */
#pragma once

#include <stdint.h>
#include <string.h>

typedef struct channel_bytes
{
   uint8_t data[8192];
   uint32_t size;
} channel_bytes;

static inline void
channel_u8(channel_bytes *b, uint32_t value)
{
   b->data[b->size++] = (uint8_t) value;
}

static inline void
channel_u16(channel_bytes *b, uint32_t value)
{
   channel_u8(b, value >> 8);
   channel_u8(b, value);
}

static inline void
channel_u32(channel_bytes *b, uint32_t value)
{
   channel_u16(b, value >> 16);
   channel_u16(b, value);
}

static inline void
channel_float(channel_bytes *b, float value)
{
   uint32_t raw;
   memcpy(&raw, &value, sizeof(raw));
   channel_u32(b, raw);
}

static inline void
channel_text(channel_bytes *b, const char *text, uint32_t size)
{
   for (uint32_t i = 0; i < size; i++) {
      channel_u8(b, i < strlen(text) ? (uint8_t) text[i] : 0u);
   }
}

static inline void
channel_set32(channel_bytes *b, uint32_t at, uint32_t value)
{
   for (uint32_t i = 0; i < 4u; i++) {
      b->data[at + i] = (uint8_t) (value >> (24u - 8u * i));
   }
}

static inline void
channel_add(channel_bytes *b, const channel_bytes *more)
{
   memcpy(b->data + b->size, more->data, more->size);
   b->size += more->size;
}

/* A U8 archive with files in its root. */
static inline void
channel_archive(channel_bytes *out, const char *const *names, const channel_bytes *const *files,
                uint32_t count)
{
   uint32_t name_bytes = 1;
   for (uint32_t i = 0; i < count; i++) {
      name_bytes += (uint32_t) strlen(names[i]) + 1u;
   }
   const uint32_t start = out->size;
   uint32_t data = (0x20u + (count + 1u) * 12u + name_bytes + 31u) & ~31u;
   channel_u32(out, 0x55AA382Du);
   channel_u32(out, 0x20);
   channel_u32(out, (count + 1u) * 12u + name_bytes);
   channel_u32(out, data);
   for (int i = 0; i < 4; i++) {
      channel_u32(out, 0);
   }
   channel_u32(out, 0x01000000u); /* the root */
   channel_u32(out, 0);
   channel_u32(out, count + 1u);
   uint32_t name = 1;
   for (uint32_t i = 0; i < count; i++) {
      channel_u32(out, name);
      channel_u32(out, data);
      channel_u32(out, files[i]->size);
      name += (uint32_t) strlen(names[i]) + 1u;
      data += files[i]->size;
   }
   channel_u8(out, 0);
   for (uint32_t i = 0; i < count; i++) {
      channel_text(out, names[i], (uint32_t) strlen(names[i]) + 1u);
   }
   while ((out->size - start) % 32u != 0) {
      channel_u8(out, 0);
   }
   for (uint32_t i = 0; i < count; i++) {
      channel_add(out, files[i]);
   }
}

/* A TPL of 4x4 texels in RGB565: the left half red, the right half blue. */
static inline void
channel_texture(channel_bytes *out)
{
   channel_u32(out, 0x0020AF30u);
   channel_u32(out, 1);
   channel_u32(out, 12);
   channel_u32(out, 20); /* the image's header; no palette */
   channel_u32(out, 0);
   channel_u16(out, 4);
   channel_u16(out, 4);
   channel_u32(out, 4);
   channel_u32(out, 64);
   while (out->size < 64u) {
      channel_u8(out, 0);
   }
   for (int i = 0; i < 16; i++) {
      channel_u16(out, i % 4 < 2 ? 0xF800u : 0x001Fu);
   }
}

/* A pane's part of a layout. */
static inline void
channel_pane(channel_bytes *out, const char *kind, uint32_t size, const char *name, float x,
             float y, float width, float height)
{
   channel_text(out, kind, 4);
   channel_u32(out, size);
   channel_u8(out, 1); /* visible */
   channel_u8(out, 4); /* placed by its middle */
   channel_u8(out, 255);
   channel_u8(out, 0);
   channel_text(out, name, 24);
   channel_float(out, x);
   channel_float(out, y);
   for (int i = 0; i < 4; i++) {
      channel_float(out, 0.0f);
   }
   channel_float(out, 1.0f);
   channel_float(out, 1.0f);
   channel_float(out, width);
   channel_float(out, height);
}

/* A 40x20 picture named "Logo" in a pane that is 10 up from the middle. */
static inline void
channel_layout(channel_bytes *out)
{
   channel_text(out, "RLYT", 4);
   channel_u32(out, 0xFEFF0008u);
   channel_u32(out, 0);
   channel_u16(out, 16);
   channel_u16(out, 7);
   channel_text(out, "txl1", 4);
   channel_u32(out, 28);
   channel_u32(out, 0x00010000u);
   channel_u32(out, 8);
   channel_u32(out, 0);
   channel_text(out, "a.tpl", 8);
   channel_text(out, "mat1", 4);
   channel_u32(out, 16u + 0x44u);
   channel_u32(out, 0x00010000u);
   channel_u32(out, 16);
   channel_text(out, "Paint", 20);
   for (int i = 0; i < 4; i++) {
      channel_u16(out, 0); /* black */
   }
   for (int i = 0; i < 4; i++) {
      channel_u16(out, 255); /* white */
   }
   while (out->size < 16u + 28u + 16u + 0x3Cu) {
      channel_u8(out, 0);
   }
   channel_u32(out, 1); /* one texture */
   channel_u32(out, 0); /* the first; not repeated */
   channel_pane(out, "pan1", 0x4C, "Root", 0.0f, 10.0f, 170.0f, 96.0f);
   channel_text(out, "pas1", 4);
   channel_u32(out, 8);
   channel_pane(out, "pic1", 0x80, "Logo", 0.0f, 0.0f, 40.0f, 20.0f);
   for (int i = 0; i < 4; i++) {
      channel_u32(out, 0xFFFFFFFFu);
   }
   channel_u16(out, 0);
   channel_u8(out, 1);
   channel_u8(out, 0);
   static const float corners[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
   for (int i = 0; i < 8; i++) {
      channel_float(out, corners[i]);
   }
   channel_text(out, "pae1", 4);
   channel_u32(out, 8);
   channel_set32(out, 8, out->size);
}

/* 160 frames: "Logo" is clear until frame 80, and there from frame 100. */
static inline void
channel_animation(channel_bytes *out)
{
   channel_text(out, "RLAN", 4);
   channel_u32(out, 0xFEFF0008u);
   channel_u32(out, 0);
   channel_u16(out, 16);
   channel_u16(out, 1);
   const uint32_t start = out->size;
   channel_text(out, "pai1", 4);
   channel_u32(out, 0);
   channel_u16(out, 160);
   channel_u16(out, 0x0100);
   channel_u16(out, 0);
   channel_u16(out, 1);
   channel_u32(out, 20);
   channel_u32(out, 24);
   channel_text(out, "Logo", 20);
   channel_u8(out, 1);
   channel_u8(out, 0);
   channel_u16(out, 0);
   channel_u32(out, 28);
   channel_text(out, "RLVC", 4);
   channel_u32(out, 0x01000000u);
   channel_u32(out, 12);
   channel_u8(out, 0);
   channel_u8(out, 16); /* the pane's alpha */
   channel_u16(out, 0x0200);
   channel_u16(out, 2);
   channel_u16(out, 0);
   channel_u32(out, 12);
   channel_float(out, 80.0f);
   channel_float(out, 0.0f);
   channel_float(out, 0.0f);
   channel_float(out, 100.0f);
   channel_float(out, 255.0f);
   channel_float(out, 0.0f);
   channel_set32(out, start + 4u, out->size - start);
   channel_set32(out, 8, out->size);
}

/* Packed with LZ77, using only plain bytes and runs of zeros. */
static inline void
channel_pack(channel_bytes *out, const channel_bytes *in)
{
   channel_text(out, "LZ77", 4);
   channel_u8(out, 0x10);
   channel_u8(out, in->size);
   channel_u8(out, in->size >> 8);
   channel_u8(out, in->size >> 16);
   uint32_t at = 0;
   while (at < in->size) {
      const uint32_t flags = out->size;
      channel_u8(out, 0);
      for (unsigned bit = 0x80u; bit != 0 && at < in->size; bit >>= 1) {
         uint32_t run = 0;
         while (at > 0 && in->data[at - 1u] == 0 && at + run < in->size && run < 18u &&
                in->data[at + run] == 0) {
            run++;
         }
         if (run >= 3u) {
            out->data[flags] |= (uint8_t) bit;
            channel_u16(out, (run - 3u) << 12); /* from one byte back */
            at += run;
         } else {
            channel_u8(out, in->data[at++]);
         }
      }
   }
}

/* A channel's first content, with the English name @p name. */
static inline void
channel_make(channel_bytes *out, const char *name)
{
   static channel_bytes texture, layout, animation, archive, icon;
   texture.size = layout.size = animation.size = archive.size = icon.size = 0;
   channel_texture(&texture);
   channel_layout(&layout);
   channel_animation(&animation);
   const char *const names[] = { "A.TPL", "icon.brlyt", "icon.brlan" };
   const channel_bytes *const files[] = { &texture, &layout, &animation };
   channel_archive(&archive, names, files, 3);
   channel_text(&icon, "IMD5", 32);
   channel_pack(&icon, &archive);

   out->size = 0;
   memset(out->data, 0, sizeof(out->data));
   memcpy(out->data + 0x80, "IMET", 4);
   for (uint32_t i = 0; i < strlen(name) && i < 21u; i++) {
      out->data[0x80u + 0x1Cu + 84u + 2u * i + 1u] = (uint8_t) name[i];
   }
   out->size = 0x640;
   const char *const outer_names[] = { "banner.bin", "icon.bin" };
   const channel_bytes *const outer_files[] = { &texture, &icon };
   channel_archive(out, outer_names, outer_files, 2);
}
