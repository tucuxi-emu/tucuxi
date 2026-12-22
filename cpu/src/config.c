/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/config.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* The names of an enum's values, in its order. */
typedef struct value_names
{
   const char *const *name;
   unsigned count;
} value_names;

static const char *const s_orientations[WII_PAD_ORIENTATION_COUNT] = {
   [WII_PAD_UPRIGHT] = "upright",
   [WII_PAD_SIDEWAYS] = "sideways",
};

static const char *const s_stick_uses[WII_PAD_STICK_USE_COUNT] = {
   [WII_PAD_STICK_NONE] = "none",
   [WII_PAD_STICK_NUNCHUK] = "nunchuk",
   [WII_PAD_STICK_DPAD] = "dpad",
};

static const char *const s_targets[WII_PAD_TARGET_COUNT] = {
   [WII_PAD_TARGET_NONE] = "none",
   [WII_PAD_TARGET_A] = "A",
   [WII_PAD_TARGET_B] = "B",
   [WII_PAD_TARGET_1] = "1",
   [WII_PAD_TARGET_2] = "2",
   [WII_PAD_TARGET_PLUS] = "plus",
   [WII_PAD_TARGET_MINUS] = "minus",
   [WII_PAD_TARGET_HOME] = "home",
   [WII_PAD_TARGET_UP] = "up",
   [WII_PAD_TARGET_DOWN] = "down",
   [WII_PAD_TARGET_LEFT] = "left",
   [WII_PAD_TARGET_RIGHT] = "right",
   [WII_PAD_TARGET_NUNCHUK_C] = "nunchuk_c",
   [WII_PAD_TARGET_NUNCHUK_Z] = "nunchuk_z",
};

/* The keys of [gamepad]: three of its own, then one per button. */
enum
{
   KEY_ORIENTATION = 0,
   KEY_LEFT_STICK,
   KEY_RIGHT_STICK,
   KEY_BUTTONS,
   KEY_COUNT = KEY_BUTTONS + WII_PAD_BUTTON_COUNT
};

static const char *const s_keys[KEY_COUNT] = {
   [KEY_ORIENTATION] = "orientation",
   [KEY_LEFT_STICK] = "left_stick",
   [KEY_RIGHT_STICK] = "right_stick",
   [KEY_BUTTONS + WII_PAD_A] = "a",
   [KEY_BUTTONS + WII_PAD_B] = "b",
   [KEY_BUTTONS + WII_PAD_X] = "x",
   [KEY_BUTTONS + WII_PAD_Y] = "y",
   [KEY_BUTTONS + WII_PAD_L] = "l",
   [KEY_BUTTONS + WII_PAD_R] = "r",
   [KEY_BUTTONS + WII_PAD_ZL] = "zl",
   [KEY_BUTTONS + WII_PAD_ZR] = "zr",
   [KEY_BUTTONS + WII_PAD_PLUS] = "plus",
   [KEY_BUTTONS + WII_PAD_MINUS] = "minus",
   [KEY_BUTTONS + WII_PAD_TV] = "tv",
   [KEY_BUTTONS + WII_PAD_LEFT_STICK_CLICK] = "left_stick_click",
   [KEY_BUTTONS + WII_PAD_RIGHT_STICK_CLICK] = "right_stick_click",
};

static value_names
key_values(unsigned key)
{
   if (key == KEY_ORIENTATION) {
      return (value_names){s_orientations, WII_PAD_ORIENTATION_COUNT};
   }
   if (key < KEY_BUTTONS) {
      return (value_names){s_stick_uses, WII_PAD_STICK_USE_COUNT};
   }
   return (value_names){s_targets, WII_PAD_TARGET_COUNT};
}

static unsigned
get_value(const wii_pad_map *map, unsigned key)
{
   if (key == KEY_ORIENTATION) {
      return (unsigned) map->orientation;
   }
   if (key < KEY_BUTTONS) {
      return (unsigned) map->stick[key - KEY_LEFT_STICK];
   }
   return (unsigned) map->button[key - KEY_BUTTONS];
}

static void
set_value(wii_pad_map *map, unsigned key, unsigned value)
{
   if (key == KEY_ORIENTATION) {
      map->orientation = (wii_pad_orientation) value;
   } else if (key < KEY_BUTTONS) {
      map->stick[key - KEY_LEFT_STICK] = (wii_pad_stick_use) value;
   } else {
      map->button[key - KEY_BUTTONS] = (wii_pad_target) value;
   }
}

/* A piece of the file; not NUL-terminated. */
typedef struct span
{
   const char *text;
   size_t size;
} span;

/* ASCII only: ctype.h depends on the locale and on char's sign. */
static char
lower(char c)
{
   return c >= 'A' && c <= 'Z' ? (char) (c - 'A' + 'a') : c;
}

static bool
is_space(char c)
{
   return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f';
}

static span
trim(span s)
{
   while (s.size > 0 && is_space(s.text[0])) {
      s.text++;
      s.size--;
   }
   while (s.size > 0 && is_space(s.text[s.size - 1u])) {
      s.size--;
   }
   return s;
}

/* The part before the first of any of these characters, or all of it. */
static span
before(span s, const char *stops)
{
   for (size_t i = 0; i < s.size; i++) {
      if (s.text[i] != '\0' && strchr(stops, s.text[i])) {
         s.size = i;
         break;
      }
   }
   return s;
}

static bool
equals(span s, const char *name)
{
   if (s.size != strlen(name)) {
      return false;
   }
   for (size_t i = 0; i < s.size; i++) {
      if (lower(s.text[i]) != lower(name[i])) {
         return false;
      }
   }
   return true;
}

/* The index of a name, or count if it is not there. */
static unsigned
find(span s, const char *const *names, unsigned count)
{
   unsigned i = 0;
   while (i < count && !equals(s, names[i])) {
      i++;
   }
   return i;
}

static void
warn(wii_config_warnings *warnings, unsigned line, const char *format, ...)
{
   if (!warnings) {
      return;
   }
   if (warnings->count < WII_CONFIG_WARNINGS_KEPT) {
      wii_config_warning *entry = &warnings->entry[warnings->count];
      entry->line = line;
      va_list args;
      va_start(args, format);
      vsnprintf(entry->text, sizeof(entry->text), format, args);
      va_end(args);
      /* The text quotes the file, which may hold anything. */
      for (char *c = entry->text; *c != '\0'; c++) {
         if (*c < ' ' || *c > '~') {
            *c = '?';
         }
      }
   }
   warnings->count++;
}

/* How much of the file a warning quotes. */
static int
quoted(span s)
{
   return s.size > 24u ? 24 : (int) s.size;
}

static void
parse_setting(wii_pad_map *map, span line, unsigned number, wii_config_warnings *warnings)
{
   span key = before(line, "=");
   if (key.size == line.size) {
      warn(warnings, number, "no '=' in '%.*s'", quoted(line), line.text);
      return;
   }
   const span value = trim((span){key.text + key.size + 1u, line.size - key.size - 1u});
   key = trim(key);
   const unsigned index = find(key, s_keys, KEY_COUNT);
   if (index == KEY_COUNT) {
      warn(warnings, number, "unknown key '%.*s'", quoted(key), key.text);
      return;
   }
   const value_names values = key_values(index);
   const unsigned choice = find(value, values.name, values.count);
   if (choice == values.count) {
      warn(warnings, number, "'%.*s' is not a value for %s", quoted(value), value.text,
           s_keys[index]);
      return;
   }
   set_value(map, index, choice);
}

/* Where the lines being read belong. */
typedef enum section
{
   SECTION_NONE = 0,
   SECTION_UNKNOWN, /* already warned about: its keys are passed over */
   SECTION_GAMEPAD
} section;

static section
parse_section(span line, unsigned number, wii_config_warnings *warnings)
{
   if (line.text[line.size - 1u] == ']') {
      const span name = trim((span){line.text + 1, line.size - 2u});
      if (equals(name, "gamepad")) {
         return SECTION_GAMEPAD;
      }
   }
   warn(warnings, number, "unknown section '%.*s', skipped", quoted(line), line.text);
   return SECTION_UNKNOWN;
}

static void
parse_line(wii_config *config, span line, unsigned number, section *where,
           wii_config_warnings *warnings)
{
   line = trim(before(line, ";#"));
   if (line.size == 0) {
      return;
   }
   if (line.size > WII_CONFIG_LINE_MAX) {
      warn(warnings, number, "line too long (over %u characters)", WII_CONFIG_LINE_MAX);
   } else if (line.text[0] == '[') {
      *where = parse_section(line, number, warnings);
   } else if (*where == SECTION_GAMEPAD) {
      parse_setting(&config->gamepad, line, number, warnings);
   } else if (*where == SECTION_NONE) {
      warn(warnings, number, "'%.*s' is not below a [section]", quoted(line), line.text);
   }
}

void
wii_config_defaults(wii_config *config)
{
   wii_pad_map_defaults(&config->gamepad);
}

void
wii_config_parse(wii_config *config, const char *text, size_t size,
                 wii_config_warnings *warnings)
{
   wii_config_defaults(config);
   if (warnings) {
      memset(warnings, 0, sizeof(*warnings));
   }
   if (size == 0) {
      return;
   }
   if (memchr(text, '\0', size)) {
      /* Most likely UTF-16, which some editors call "Unicode". */
      warn(warnings, 0, "not a plain text file; save it as UTF-8");
      return;
   }
   span rest = {text, size};
   if (rest.size >= 3u && memcmp(rest.text, "\xEF\xBB\xBF", 3) == 0) {
      rest.text += 3;
      rest.size -= 3u;
   }
   section where = SECTION_NONE;
   for (unsigned number = 1; rest.size > 0; number++) {
      const span line = before(rest, "\n");
      const size_t used = line.size < rest.size ? line.size + 1u : line.size;
      rest.text += used;
      rest.size -= used;
      parse_line(config, line, number, &where, warnings);
   }
}

/* Append to text, cutting what does not fit; *used counts it all the same. */
static void
append(char *text, size_t size, size_t *used, const char *format, ...)
{
   const size_t at = *used < size ? *used : size;
   va_list args;
   va_start(args, format);
   const int length = vsnprintf(at < size ? text + at : NULL, size - at, format, args);
   va_end(args);
   *used += length > 0 ? (size_t) length : 0u;
}

/* The comment above a key, or NULL. */
static const char *
key_comment(unsigned key)
{
   switch (key) {
   case KEY_ORIENTATION:
      return "\n; How the Wii Remote is held: upright, or sideways like a NES controller.\n"
             "; Sideways turns the D-pad and the tilt to match.\n";
   case KEY_LEFT_STICK:
      return "\n; What each stick moves: nunchuk, dpad or none.\n";
   case KEY_BUTTONS:
      return "\n; What each GamePad button presses: A, B, 1, 2, plus, minus, home, up, down,\n"
             "; left, right, nunchuk_c, nunchuk_z or none. Here up, down, left and right\n"
             "; are the Wii Remote's own directions; sideways does not turn them.\n";
   default:
      return NULL;
   }
}

size_t
wii_config_format(const wii_config *config, char *text, size_t size)
{
   size_t used = 0;
   append(text, size, &used,
          "; Tucuxi's settings. Edit them with any text editor; they are read each time\n"
          "; a program starts. Lines that start with ; or # are comments.\n"
          "; A setting with a mistake keeps its default, and sd:/vm_test.txt says on\n"
          "; which line it is. Delete this file to get the defaults back.\n"
          "\n"
          "[gamepad]\n"
          "; For the GamePad only; real Wii Remotes work as they are. The Wii sees a\n"
          "; Nunchuk when a stick or a button below is set to one. For programs that\n"
          "; want a Wii Remote alone, set all of those to something else.\n");
   for (unsigned key = 0; key < KEY_COUNT; key++) {
      const char *comment = key_comment(key);
      append(text, size, &used, "%s%s = %s\n", comment ? comment : "", s_keys[key],
             key_values(key).name[get_value(&config->gamepad, key)]);
   }
   return used < size ? used : 0u;
}

void
wii_config_summary(const wii_config *config, const wii_config_warnings *warnings,
                   char *text, size_t size)
{
   size_t used = 0;
   append(text, size, &used, "config gamepad");
   for (unsigned key = 0; key < KEY_COUNT; key++) {
      append(text, size, &used, " %s=%s", s_keys[key],
             key_values(key).name[get_value(&config->gamepad, key)]);
   }
   append(text, size, &used, "\n");
   if (!warnings) {
      return;
   }
   for (unsigned i = 0; i < warnings->count && i < WII_CONFIG_WARNINGS_KEPT; i++) {
      append(text, size, &used, "config warning line %u: %s\n", warnings->entry[i].line,
             warnings->entry[i].text);
   }
   if (warnings->count > WII_CONFIG_WARNINGS_KEPT) {
      append(text, size, &used, "config warnings not shown: %u\n",
             warnings->count - WII_CONFIG_WARNINGS_KEPT);
   }
}
