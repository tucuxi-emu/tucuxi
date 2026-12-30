/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/sysconf.h"

#include <string.h>

/* Room for the offset table; the default image has 22 items. */
#define SYSCONF_MAX_ITEMS 64u
#define SYSCONF_FOOTER_OFFSET (WII_SYSCONF_SIZE - 4u)

/* IPL.SADR, the "simple address" (country and region) record. Its first byte
 * is the country code; 0x31 is the United States. */
#define SYSCONF_SADR_SIZE 0x1007u
#define SYSCONF_SADR_COUNTRY_USA 0x31u

/* BT.DINF holds a count byte, then 6-byte address + 64-byte name records. */
#define BT_REMOTE_NAME "Nintendo RVL-CNT-01"

/* IPL.NIK: the console nickname, ten UTF-16 code units plus a terminator. */
#define SYSCONF_NICKNAME_SIZE 0x16u
/* IPL.PC: parental control settings; zero means disabled. */
#define SYSCONF_PARENTAL_SIZE 0x4Au

/* setting.txt key, from libogc __CONF_DecryptTextBuffer. */
#define SETTING_TXT_KEY 0x73B5DBFAu

typedef struct sysconf_writer
{
   uint8_t *image;
   unsigned count;
   /* Next free byte for item data. */
   size_t cursor;
   /* Item offsets, written into the table once the count is known. */
   uint16_t offsets[SYSCONF_MAX_ITEMS];
   bool overflow;
} sysconf_writer;

static void
put_u16(uint8_t *at, uint16_t value)
{
   at[0] = (uint8_t) (value >> 8);
   at[1] = (uint8_t) value;
}

static void
put_u32(uint8_t *at, uint32_t value)
{
   at[0] = (uint8_t) (value >> 24);
   at[1] = (uint8_t) (value >> 16);
   at[2] = (uint8_t) (value >> 8);
   at[3] = (uint8_t) value;
}

static uint16_t
get_u16(const uint8_t *at)
{
   return (uint16_t) ((at[0] << 8) | at[1]);
}

/* Bytes of the length prefix and fixed data size of each type. */
static size_t
type_prefix_size(wii_sysconf_type type)
{
   switch (type) {
   case WII_SYSCONF_BIGARRAY:
      return 2;
   case WII_SYSCONF_SMALLARRAY:
      return 1;
   default:
      return 0;
   }
}

static size_t
type_fixed_size(wii_sysconf_type type)
{
   switch (type) {
   case WII_SYSCONF_BYTE:
   case WII_SYSCONF_BOOL:
      return 1;
   case WII_SYSCONF_SHORT:
      return 2;
   case WII_SYSCONF_LONG:
      return 4;
   case WII_SYSCONF_LONGLONG:
      return 8;
   default:
      return 0;
   }
}

/* Append one item. For arrays @p data may be NULL to leave the data zeroed.
 * Item data for fixed-size types is passed big-endian in @p data. */
static uint8_t *
add_item(sysconf_writer *writer, wii_sysconf_type type, const char *name,
         const uint8_t *data, size_t length)
{
   const size_t name_length = strlen(name);
   const size_t prefix = type_prefix_size(type);
   const size_t fixed = type_fixed_size(type);

   if (fixed != 0) {
      length = fixed;
   }
   /* The end-of-items offset follows the table, so reserve one more slot. */
   const size_t table_end = 6u + 2u * (SYSCONF_MAX_ITEMS + 1u);
   const size_t item_size = 1u + name_length + prefix + length;
   if (writer->overflow || writer->count == SYSCONF_MAX_ITEMS || name_length == 0 ||
       name_length > 32 || length == 0 ||
       (type == WII_SYSCONF_SMALLARRAY && length > 0x100u) ||
       (type == WII_SYSCONF_BIGARRAY && length > 0x10000u) ||
       writer->cursor < table_end ||
       writer->cursor + item_size > SYSCONF_FOOTER_OFFSET) {
      writer->overflow = true;
      return NULL;
   }

   uint8_t *item = writer->image + writer->cursor;
   item[0] = (uint8_t) (((unsigned) type << 5) | (unsigned) (name_length - 1u));
   memcpy(item + 1, name, name_length);
   uint8_t *payload = item + 1 + name_length;
   if (type == WII_SYSCONF_BIGARRAY) {
      put_u16(payload, (uint16_t) (length - 1u));
   } else if (type == WII_SYSCONF_SMALLARRAY) {
      payload[0] = (uint8_t) (length - 1u);
   }
   payload += prefix;
   if (data) {
      memcpy(payload, data, length);
   } else {
      memset(payload, 0, length);
   }

   writer->offsets[writer->count++] = (uint16_t) writer->cursor;
   writer->cursor += item_size;
   return payload;
}

static void
add_u8(sysconf_writer *writer, wii_sysconf_type type, const char *name, uint8_t value)
{
   add_item(writer, type, name, &value, 1);
}

static void
add_u32(sysconf_writer *writer, const char *name, uint32_t value)
{
   uint8_t bytes[4];
   put_u32(bytes, value);
   add_item(writer, WII_SYSCONF_LONG, name, bytes, 4);
}

void
wii_sysconf_default_options(wii_sysconf_options *options)
{
   memset(options, 0, sizeof(*options));
   options->language = 1;
   options->widescreen = 0;
   options->progressive = 0;
   options->eurgb60 = 0;
   options->sensor_bar_top = 1;
   options->has_remote = false;
}

static void
add_bluetooth_items(sysconf_writer *writer, const wii_sysconf_options *options)
{
   uint8_t *devices = add_item(writer, WII_SYSCONF_BIGARRAY, "BT.DINF", NULL,
                               WII_SYSCONF_BT_DINF_SIZE);
   if (devices && options->has_remote) {
      devices[0] = 1;
      memcpy(devices + 1, options->remote_bdaddr, 6);
      memcpy(devices + 1 + 6, BT_REMOTE_NAME, strlen(BT_REMOTE_NAME));
   }
   add_item(writer, WII_SYSCONF_BIGARRAY, "BT.CDIF", NULL, WII_SYSCONF_BT_CDIF_SIZE);
   /* Sensitivity 3 of 1-5, speaker volume 0x58, rumble on: the IPL defaults. */
   add_u32(writer, "BT.SENS", 3);
   add_u8(writer, WII_SYSCONF_BYTE, "BT.BAR", options->sensor_bar_top ? 1u : 0u);
   add_u8(writer, WII_SYSCONF_BYTE, "BT.SPKV", 0x58);
   add_u8(writer, WII_SYSCONF_BYTE, "BT.MOT", 1);
}

static void
add_ipl_items(sysconf_writer *writer, const wii_sysconf_options *options)
{
   add_u32(writer, "IPL.CB", 0);
   add_u8(writer, WII_SYSCONF_BYTE, "IPL.AR", options->widescreen ? 1u : 0u);
   add_u8(writer, WII_SYSCONF_BYTE, "IPL.SSV", 1);
   add_u8(writer, WII_SYSCONF_BYTE, "IPL.LNG", options->language);
   uint8_t *address = add_item(writer, WII_SYSCONF_BIGARRAY, "IPL.SADR", NULL,
                               SYSCONF_SADR_SIZE);
   if (address) {
      address[0] = SYSCONF_SADR_COUNTRY_USA;
   }
   /* Initial setup and the EULA are done, so the system menu would not stop. */
   add_u8(writer, WII_SYSCONF_BOOL, "IPL.CD", 1);
   add_u8(writer, WII_SYSCONF_BOOL, "IPL.CD2", 1);
   add_u8(writer, WII_SYSCONF_BOOL, "IPL.EULA", 1);
   add_u8(writer, WII_SYSCONF_BYTE, "IPL.PGS", options->progressive ? 1u : 0u);
   add_u8(writer, WII_SYSCONF_BYTE, "IPL.E60", options->eurgb60 ? 1u : 0u);
   add_u8(writer, WII_SYSCONF_BYTE, "IPL.DH", 0);
   /* Stereo. */
   add_u8(writer, WII_SYSCONF_BYTE, "IPL.SND", 1);
   /* IPL.IDL is {shutdown mode, idle LED}: standby with the LED dim. */
   const uint8_t idle[2] = { 0, 1 };
   add_item(writer, WII_SYSCONF_SMALLARRAY, "IPL.IDL", idle, sizeof(idle));
   /* Nickname "Wii" as UTF-16BE. */
   uint8_t nickname[SYSCONF_NICKNAME_SIZE] = { 0, 'W', 0, 'i', 0, 'i' };
   add_item(writer, WII_SYSCONF_SMALLARRAY, "IPL.NIK", nickname, sizeof(nickname));
   add_item(writer, WII_SYSCONF_SMALLARRAY, "IPL.PC", NULL, SYSCONF_PARENTAL_SIZE);
   add_u32(writer, "NET.WCFG", 0);
   /* The Wii MotionPlus video was seen. Games that need one start a program of
    * its own for the video, once per console. */
   add_u8(writer, WII_SYSCONF_BOOL, WII_SYSCONF_MOTIONPLUS_MOVIE, 1);
}

bool
wii_sysconf_build(const wii_sysconf_options *options, uint8_t *image, size_t image_size)
{
   wii_sysconf_options defaults;
   sysconf_writer writer;

   if (!image || image_size < WII_SYSCONF_SIZE) {
      return false;
   }
   if (!options) {
      wii_sysconf_default_options(&defaults);
      options = &defaults;
   }

   memset(image, 0, WII_SYSCONF_SIZE);
   memset(&writer, 0, sizeof(writer));
   writer.image = image;
   writer.cursor = 6u + 2u * (SYSCONF_MAX_ITEMS + 1u);

   add_bluetooth_items(&writer, options);
   add_ipl_items(&writer, options);
   if (writer.overflow) {
      return false;
   }

   /* The table sits right after the count, so close the gap the reserved
    * table left: move the items down and fix the offsets. */
   const size_t table_end = 6u + 2u * (writer.count + 1u);
   const size_t reserved_end = 6u + 2u * (SYSCONF_MAX_ITEMS + 1u);
   const size_t shift = reserved_end - table_end;
   memmove(image + table_end, image + reserved_end, writer.cursor - reserved_end);
   memset(image + writer.cursor - shift, 0, shift);

   memcpy(image, "SCv0", 4);
   put_u16(image + 4, (uint16_t) writer.count);
   for (unsigned i = 0; i < writer.count; i++) {
      put_u16(image + 6 + 2 * i, (uint16_t) (writer.offsets[i] - shift));
   }
   put_u16(image + 6 + 2 * writer.count, (uint16_t) (writer.cursor - shift));
   memcpy(image + SYSCONF_FOOTER_OFFSET, "SCed", 4);
   return true;
}

bool
wii_sysconf_find(const uint8_t *image, size_t image_size, const char *name,
                 wii_sysconf_type *type, const uint8_t **data, size_t *length)
{
   if (!image || !name || image_size < WII_SYSCONF_SIZE ||
       memcmp(image, "SCv0", 4) != 0) {
      return false;
   }

   const size_t name_length = strlen(name);
   const unsigned count = get_u16(image + 4);
   if (6u + 2u * (size_t) count > WII_SYSCONF_SIZE) {
      return false;
   }

   for (unsigned i = 0; i < count; i++) {
      const size_t offset = get_u16(image + 6 + 2 * i);
      if (offset >= SYSCONF_FOOTER_OFFSET) {
         return false;
      }
      const uint8_t header = image[offset];
      const size_t item_name_length = (header & 0x1Fu) + 1u;
      const wii_sysconf_type item_type = (wii_sysconf_type) (header >> 5);
      if (item_name_length != name_length ||
          offset + 1u + item_name_length + 2u > SYSCONF_FOOTER_OFFSET ||
          memcmp(image + offset + 1, name, name_length) != 0) {
         continue;
      }

      const uint8_t *payload = image + offset + 1u + item_name_length;
      size_t item_length = type_fixed_size(item_type);
      if (item_type == WII_SYSCONF_BIGARRAY) {
         item_length = (size_t) get_u16(payload) + 1u;
      } else if (item_type == WII_SYSCONF_SMALLARRAY) {
         item_length = (size_t) payload[0] + 1u;
      } else if (item_length == 0) {
         return false;
      }
      payload += type_prefix_size(item_type);
      if ((size_t) (payload - image) + item_length > SYSCONF_FOOTER_OFFSET) {
         return false;
      }
      if (type) {
         *type = item_type;
      }
      if (data) {
         *data = payload;
      }
      if (length) {
         *length = item_length;
      }
      return true;
   }
   return false;
}

bool
wii_sysconf_add_bool(uint8_t *image, size_t image_size, const char *name, bool value)
{
   if (!image || !name || image_size < WII_SYSCONF_SIZE || memcmp(image, "SCv0", 4) != 0 ||
       wii_sysconf_find(image, image_size, name, NULL, NULL, NULL)) {
      return false;
   }
   const size_t name_length = strlen(name);
   const unsigned count = get_u16(image + 4);
   const size_t table_end = 6u + 2u * ((size_t) count + 1u);
   if (name_length == 0 || name_length > 32u || table_end > SYSCONF_FOOTER_OFFSET) {
      return false;
   }
   const size_t end = get_u16(image + table_end - 2u);
   const size_t item_size = 1u + name_length + 1u;
   if (end < table_end || end + 2u + item_size > SYSCONF_FOOTER_OFFSET) {
      return false;
   }
   /* The table is one longer, so the items move by that much. */
   memmove(image + table_end + 2u, image + table_end, end - table_end);
   for (unsigned i = 0; i <= count; i++) {
      put_u16(image + 6u + 2u * i, (uint16_t) (get_u16(image + 6u + 2u * i) + 2u));
   }
   put_u16(image + 4, (uint16_t) (count + 1u));
   put_u16(image + table_end, (uint16_t) (end + 2u + item_size));
   uint8_t *item = image + end + 2u;
   item[0] = (uint8_t) ((unsigned) WII_SYSCONF_BOOL << 5 | (unsigned) (name_length - 1u));
   memcpy(item + 1, name, name_length);
   item[1 + name_length] = value ? 1u : 0u;
   return true;
}

void
wii_setting_txt_crypt(uint8_t *data, size_t size)
{
   uint32_t key = SETTING_TXT_KEY;
   for (size_t i = 0; i < size; i++) {
      data[i] ^= (uint8_t) key;
      key = (key << 1) | (key >> 31);
   }
}

bool
wii_setting_txt_build(uint8_t *image, size_t image_size)
{
   static const char text[] = "AREA=USA\r\n"
                              "MODEL=RVL-001(USA)\r\n"
                              "DVD=0\r\n"
                              "MPCH=0x7FFE\r\n"
                              "CODE=LU\r\n"
                              "SERNO=000000000\r\n"
                              "VIDEO=NTSC\r\n"
                              "GAME=US\r\n";

   if (!image || image_size < WII_SETTING_TXT_SIZE) {
      return false;
   }
   memset(image, 0, WII_SETTING_TXT_SIZE);
   memcpy(image, text, sizeof(text) - 1u);
   wii_setting_txt_crypt(image, WII_SETTING_TXT_SIZE);
   return true;
}

/* BT.DINF records: 6-byte address, 64-byte name. */
#define BT_DINF_RECORD 70u
#define BT_DINF_REGISTERED 10u
#define BT_DINF_ACTIVE 4u

static bool
write_device(uint8_t *record, const uint8_t stored[6])
{
   uint8_t wanted[BT_DINF_RECORD];
   memset(wanted, 0, sizeof(wanted));
   memcpy(wanted, stored, 6);
   memcpy(wanted + 6, BT_REMOTE_NAME, strlen(BT_REMOTE_NAME));
   if (memcmp(record, wanted, sizeof(wanted)) == 0) {
      return false;
   }
   memcpy(record, wanted, sizeof(wanted));
   return true;
}

bool
wii_sysconf_register_remote(uint8_t *image, size_t image_size, unsigned slot,
                            const uint8_t bdaddr[6])
{
   wii_sysconf_type type;
   const uint8_t *found = NULL;
   size_t length = 0;
   uint8_t stored[6];

   if (!image || !bdaddr || slot >= BT_DINF_ACTIVE ||
       !wii_sysconf_find(image, image_size, "BT.DINF", &type, &found, &length) ||
       type != WII_SYSCONF_BIGARRAY || length < WII_SYSCONF_BT_DINF_SIZE) {
      return false;
   }
   for (unsigned i = 0; i < 6u; i++) {
      stored[i] = bdaddr[5u - i];
   }
   uint8_t *devices = image + (found - image);
   unsigned count = devices[0];
   if (count > BT_DINF_REGISTERED) {
      count = BT_DINF_REGISTERED;
   }

   bool changed = false;
   bool registered = false;
   for (unsigned i = 0; i < count; i++) {
      registered = registered || memcmp(devices + 1 + i * BT_DINF_RECORD, stored, 6) == 0;
   }
   if (!registered) {
      if (count == BT_DINF_REGISTERED) {
         return false;
      }
      write_device(devices + 1 + count * BT_DINF_RECORD, stored);
      devices[0] = (uint8_t) (count + 1u);
      changed = true;
   }
   uint8_t *active = devices + 1 + (BT_DINF_REGISTERED + slot) * BT_DINF_RECORD;
   return write_device(active, stored) || changed;
}
