/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "vm/console_keys.h"

#include <stdio.h>

#include <coreinit/ios.h>

#include "wii/crypto.h"

/* Mocha's interface, as libmocha's source describes it
 * (https://github.com/wiiu-env/libmocha). No code is copied. */
#define MOCHA_DEVICE "/dev/iosuhax"
#define MOCHA_READ_OTP 0x08u

static bool
read_console(uint8_t *otp)
{
   const IOSHandle mocha = IOS_Open(MOCHA_DEVICE, (IOSOpenMode) 0);
   if (mocha < 0) {
      return false;
   }
   const IOSError error = IOS_Ioctl(mocha, MOCHA_READ_OTP, NULL, 0, otp, WII_OTP_SIZE);
   IOS_Close(mocha);
   return error >= 0;
}

static bool
read_dump(uint8_t *otp, const char *path)
{
   FILE *file = fopen(path, "rb");
   if (!file) {
      return false;
   }
   setvbuf(file, NULL, _IONBF, 0); /* no copy stays in a buffer */
   const bool read = fread(otp, 1, WII_OTP_SIZE, file) == WII_OTP_SIZE;
   fclose(file);
   return read;
}

bool
console_keys_read(uint8_t otp[WII_OTP_SIZE], const char *dump)
{
   if (read_console(otp) || read_dump(otp, dump)) {
      return true;
   }
   wii_wipe(otp, WII_OTP_SIZE);
   return false;
}
