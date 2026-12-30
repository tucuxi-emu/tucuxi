# Third-party notices

Tucuxi's own code is under the GNU General Public License, version 2 or
later (see `LICENSE`). Release packages may also contain the following
third-party software and artwork.

## The Tucuxi icon

The icon (`docs/images/tucuxi-icon.png`, `tools/wiiuprogs/meta/icon.png`, and
the icon inside each `.wuhb`) is adapted from a photograph of a river dolphin
(*Sotalia fluviatilis*) by Allen Sheffield from USA, via Wikimedia Commons
(<https://upload.wikimedia.org/wikipedia/commons/9/9c/Sotalia_fluviatilis_Amazon_River_Dolphin.jpg>),
licensed under CC BY 2.0 (<https://creativecommons.org/licenses/by/2.0/>).
The dolphin's outline was traced from the photograph and redrawn as a flat
illustration with a new background, waves and lettering.

## `console_demo.dol` (sample program)

The sample Wii program `console_demo.dol` is built from
`tools/wiiprogs/console_demo` with devkitPPC and links:

- **libogc**, whose licence follows below. Parts of its threading code are
  derived from RTEMS; the RTEMS terms below ask that binary distributions
  reproduce their notice, which this file does.
- **newlib** (the C library), under the licences listed in its
  `COPYING.NEWLIB`: <https://sourceware.org/git/?p=newlib-cygwin.git;a=blob;f=COPYING.NEWLIB>.
- **libgcc**, under the GCC Runtime Library Exception.

## `wpad_test.dol` (sample program)

The sample Wii program `wpad_test.dol` is built from
`tools/wiiprogs/wpad_test` with devkitPPC. It links everything
`console_demo.dol` does, plus libogc's Wii Remote library (libwiiuse, under
the libogc licence below) and Bluetooth stack (libbte). libbte is based on the
lwBT Bluetooth stack, whose notice follows below.

## The file manager (`wiiu/vm/sd/apps/file_manager`)

Its `boot.dol` is built from `tools/wiiprogs/file_manager` with devkitPPC. It
links everything `wpad_test.dol` does, plus **libfat** (libdvm,
<https://github.com/devkitPro/libdvm>), copyright fincs, devkitPro, under the Zope
Public License 2.1 below. libdvm contains the **FatFs** module by ChaN
(<http://elm-chan.org/fsw/ff/>), whose licence asks nothing of binaries.

`vm_test.wuhb` and `launcher.wuhb` are built with wut and do not contain
libogc.

## Libraries in `launcher.wuhb` and `vm_test.wuhb`

Both contain **CafeGLSL** (<https://github.com/Exzap/CafeGLSL>), a shader
compiler based on Mesa, under the MIT licence.

`launcher.wuhb` also contains, from devkitPro's packages:

- **FreeType** (<https://freetype.org>), used under the GNU General Public
  License, version 2 or later, one of the two licences it is offered under.
- **libpng** (<http://www.libpng.org>), under the PNG Reference Library
  License.
- **zlib** (<https://zlib.net>), under the zlib licence.
- **bzip2** (<https://sourceware.org/bzip2/>), copyright 1996-2019 Julian R
  Seward, under its BSD-style licence.
- **Brotli** (<https://github.com/google/brotli>), copyright 2009, 2010,
  2013-2016 by the Brotli Authors, under the MIT licence below.

- **libcurl** (<https://curl.se>), copyright 1996-2024 Daniel Stenberg and many
  contributors, under the curl licence below.
- **Mbed TLS** (<https://www.trustedfirmware.org/projects/mbed-tls/>), used
  under the GNU General Public License, version 2 or later, one of the two
  licences it is offered under.
- **Mozilla's list of certificate authorities**, unmodified as packaged by
  Debian (`ca-certificates`), under the Mozilla Public License 2.0
  (<https://mozilla.org/MPL/2.0/>). It is the file `cacert.pem` in the bundle;
  its source is <https://packages.debian.org/source/stable/ca-certificates>.

Both also contain **FatFs** R0.16 by ChaN (<https://elm-chan.org/fsw/ff/>), to read
USB drives. Its source and licence are in `cpu/third_party/fatfs`.

The menu's text uses the console's own font, which is not distributed.

## LibreShop (`wiiu/vm/sd/apps/libreshop`)

The release package includes LibreShop 0.2, a Wii homebrew downloader by
The LibreShop Team, unmodified from its official release
(<https://github.com/OpenShopChannel/libreshop-client/releases/tag/0.2>).
LibreShop is free software under the GNU General Public License, version 3
(`LICENSE-LibreShop.txt` in the package). Its complete source for this
version is in the package, as
`wiiu/vm/docs/sources/libreshop-client-0.2-source.tar.gz`, and at
<https://github.com/OpenShopChannel/libreshop-client/tree/0.2>.

LibreShop links libogc, libfat, libwiiuse and libbte (covered above), and
libcurl, libzip, zlib, libbzip2, mbed TLS, libpng, jansson and wiisocket,
each under its own licence; LibreShop lists them on its acknowledgements
screen. It is a separate program that Tucuxi runs; it is not part of
Tucuxi.

## Licence texts

### MIT licence (CafeGLSL, Brotli)

```text
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

### curl licence (libcurl)

```text
Permission to use, copy, modify, and distribute this software for any purpose
with or without fee is hereby granted, provided that the above copyright
notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF THIRD PARTY RIGHTS. IN
NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE
OR OTHER DEALINGS IN THE SOFTWARE.

Except as contained in this notice, the name of a copyright holder shall not
be used in advertising or otherwise to promote the sale, use or other dealings
in this Software without prior written authorization of the copyright holder.
```

### libogc

```text
  libogc copyright (C) 2004 - 2025
    Michael Wiedenbauer (shagkur)
    Dave Murphy (WinterMute)

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any
  damages arising from the use of this software.

  Permission is granted to anyone to use this software for any
  purpose, including commercial applications, and to alter it and
  redistribute it freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you
     must not claim that you wrote the original software. If you use
     this software in a product, an acknowledgment in the product
     documentation would be appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and
     must not be misrepresented as being the original software.
  3. This notice may not be removed or altered from any source
     distribution.

Portions of this library, notably the threading code, were inspired by and
derived from code written for the RTEMS project (https://www.rtems.org/) by
On-Line Applications Research Corporation.

  COPYRIGHT (c) 1989-1999 On-Line Applications Research Corporation (OAR).
  Copyright (C) 1999  Eric Valette (eric.valette@free.fr)


  Redistribution and use in source and binary forms, with or without
  modification, are permitted provided that the following conditions
  are met:
  1. Redistributions of source code must retain the above copyright
      notice, this list of conditions and the following disclaimer.
  2. Redistributions in binary form must reproduce the above copyright
     notice, this list of conditions and the following disclaimer in the
     documentation and/or other materials provided with the distribution.

 THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
 AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
 LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
 CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
 POSSIBILITY OF SUCH DAMAGE.
```

### Zope Public License 2.1 (libfat)

```text
Zope Public License (ZPL) Version 2.1

A copyright notice accompanies this license document that identifies the copyright holders.

This license has been certified as open source. It has also been designated as GPL compatible by the Free Software Foundation (FSF).

Redistribution and use in source and binary forms, with or without modification, are permitted provided that the following conditions are met:

     1.  Redistributions in source code must retain the accompanying copyright notice, this list of conditions, and the following disclaimer.

     2.  Redistributions in binary form must reproduce the accompanying copyright notice, this list of conditions, and the following disclaimer in the documentation and/or other materials provided with the distribution.

     3.  Names of the copyright holders must not be used to endorse or promote products derived from this software without prior written permission from the copyright holders.

     4.  The right to distribute this software or to use it for any purpose does not give you the right to use Servicemarks (sm) or Trademarks (tm) of the copyright holders. Use of them is covered by separate agreement with the copyright holders.

     5.  If any files are modified, you must cause the modified files to carry prominent notices stating that you changed the files and the date of any change.

Disclaimer

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS ``AS IS'' AND ANY EXPRESSED OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDERS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

### lwBT (in libbte)

```text
Copyright (c) 2003 EISLAB, Lulea University of Technology.
All rights reserved.

Redistribution and use in source and binary forms, with or without modification,
are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice,
   this list of conditions and the following disclaimer.
2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.
3. The name of the author may not be used to endorse or promote products
   derived from this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR IMPLIED
WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT
SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT
OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING
IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY
OF SUCH DAMAGE.

This file is part of the lwBT Bluetooth stack.

Author: Conny Ohult <conny@sm.luth.se>
```
