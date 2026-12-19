/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * Raw GX capture fixture.
 *
 * This app deliberately does not call GX_Init. It writes a minimal CP/VAT
 * command stream and one triangle to the write-gather pipe, then exits with
 * sc. The host VM can therefore verify the capture/decoder path without
 * needing the full GX device model that libogc's GX_Init currently exercises.
 */

#include <stdint.h>

#define WGPIPE ((volatile uint32_t *) 0xCC008000u)

static uint32_t
be32(const uint8_t *bytes)
{
   return ((uint32_t) bytes[0] << 24) | ((uint32_t) bytes[1] << 16) |
          ((uint32_t) bytes[2] << 8) | (uint32_t) bytes[3];
}

static void
put_float(uint8_t *cursor, float value)
{
   union {
      float f;
      uint32_t u;
   } bits;
   bits.f = value;
   cursor[0] = (uint8_t) (bits.u >> 24);
   cursor[1] = (uint8_t) (bits.u >> 16);
   cursor[2] = (uint8_t) (bits.u >> 8);
   cursor[3] = (uint8_t) bits.u;
}

static void
write_pipe(const uint8_t *bytes, unsigned length)
{
   for (unsigned offset = 0; offset < length; offset += 4) {
      uint8_t word[4] = { 0, 0, 0, 0 };
      const unsigned remaining = length - offset;
      const unsigned count = remaining < 4 ? remaining : 4;
      for (unsigned i = 0; i < count; i++) {
         word[i] = bytes[offset + i];
      }
      *WGPIPE = be32(word);
   }
}

int
main(void)
{
   uint8_t stream[64];
   unsigned cursor = 0;

   /* CP VCD_LO: position direct + colour 0 direct. */
   const uint8_t vcd[] = { 0x08, 0x50, 0x00, 0x00, 0x22, 0x00 };
   /* CP VAT A0: position xyz float, colour RGBA8. */
   const uint8_t vat[] = { 0x08, 0x70, 0x00, 0x01, 0x60, 0x09 };
   for (unsigned i = 0; i < sizeof(vcd); i++) {
      stream[cursor++] = vcd[i];
   }
   for (unsigned i = 0; i < sizeof(vat); i++) {
      stream[cursor++] = vat[i];
   }

   /* GX_TRIANGLES, VAT 0, three vertices. */
   stream[cursor++] = 0x90;
   stream[cursor++] = 0x00;
   stream[cursor++] = 0x03;

   const float positions[3][3] = {
      { 320.0f, 80.0f, 0.0f },
      { 80.0f, 400.0f, 0.0f },
      { 560.0f, 400.0f, 0.0f },
   };
   const uint8_t colours[3][4] = {
      { 255, 0, 0, 255 },
      { 0, 255, 0, 255 },
      { 0, 0, 255, 255 },
   };
   for (unsigned vertex = 0; vertex < 3; vertex++) {
      for (unsigned component = 0; component < 3; component++) {
         put_float(stream + cursor, positions[vertex][component]);
         cursor += 4;
      }
      for (unsigned component = 0; component < 4; component++) {
         stream[cursor++] = colours[vertex][component];
      }
   }

   write_pipe(stream, cursor);

   /* The host and Wii U runners end the run at an sc with the exit marker
    * in r0 (WII_SC_EXIT_MARKER, "TUCX"); any other sc is a system call. */
   __asm__ volatile("lis 0, 0x5455\n\tori 0, 0, 0x4358\n\tsc" : : : "r0", "memory");
   for (;;) {
   }
}
