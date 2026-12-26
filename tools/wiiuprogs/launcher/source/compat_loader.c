/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "compat_loader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <coreinit/time.h>
#include <curl/curl.h>

#include "vm/file.h"

/* Core 0: the menu draws on core 1. */
#define LOADER_CORE OS_THREAD_ATTRIB_AFFINITY_CPU0
/** Certificates of the authorities that sign web sites, from the build
 * image's ca-certificates (see CMakeLists.txt). */
#define CERTIFICATES "/vol/content/cacert.pem"

/** The text being received. */
typedef struct download
{
   char *text;
   size_t size;
   const uint32_t *cancelled;
} download;

static bool
is_set(const uint32_t *flag)
{
   return __atomic_load_n(flag, __ATOMIC_ACQUIRE) != 0u;
}

static void
finish(compat_result *result)
{
   __atomic_store_n(&result->done, 1u, __ATOMIC_RELEASE);
}

/* curl: more of the text. Taking less than given ends the transfer. */
static size_t
receive(char *data, size_t size, size_t count, void *user)
{
   download *in = user;
   const size_t bytes = size * count;
   if (bytes > COMPAT_MAX_FILE - in->size) {
      return 0;
   }
   memcpy(in->text + in->size, data, bytes);
   in->size += bytes;
   return bytes;
}

/* curl: called about once a second, also while nothing arrives. */
static int
progress(void *user, curl_off_t total, curl_off_t now, curl_off_t up_total, curl_off_t up_now)
{
   (void) total;
   (void) now;
   (void) up_total;
   (void) up_now;
   const download *in = user;
   return is_set(in->cancelled) ? 1 : 0;
}

/* Ask for the list. Says why not in `message`. */
static bool
fetch(download *in, char *message, size_t message_size)
{
   size_t certificates_size = 0;
   uint8_t *certificates = vm_read_file(CERTIFICATES, &certificates_size);
   if (!certificates) {
      snprintf(message, message_size, "no certificates");
      return false;
   }
   CURL *curl = curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK ? curl_easy_init() : NULL;
   if (!curl) {
      snprintf(message, message_size, "curl did not start");
      free(certificates);
      return false;
   }
   struct curl_blob blob = { certificates, certificates_size, CURL_BLOB_NOCOPY };
   char error[CURL_ERROR_SIZE] = "";
   curl_easy_setopt(curl, CURLOPT_URL, COMPAT_URL);
   curl_easy_setopt(curl, CURLOPT_USERAGENT, "Tucuxi");
   curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
   curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
   curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
   curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
   /* Without this the list could come from anybody on the network. */
   const CURLcode trust = curl_easy_setopt(curl, CURLOPT_CAINFO_BLOB, &blob);
   curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
   curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
   curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
   curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
   curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
   curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
   curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
   curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, receive);
   curl_easy_setopt(curl, CURLOPT_WRITEDATA, in);
   curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
   curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
   curl_easy_setopt(curl, CURLOPT_XFERINFODATA, in);
   const CURLcode code = trust == CURLE_OK ? curl_easy_perform(curl) : trust;
   if (code != CURLE_OK) {
      snprintf(message, message_size, "%s (%d)", error[0] ? error : curl_easy_strerror(code),
               (int) code);
   }
   curl_easy_cleanup(curl);
   curl_global_cleanup();
   free(certificates);
   return code == CURLE_OK;
}

static void
save(const char *path, const char *text, size_t size)
{
   /* A copy cut short by a power loss is refused when it is read. */
   FILE *file = fopen(path, "wb");
   if (file) {
      (void) fwrite(text, 1, size, file);
      fclose(file);
   }
}

static void
run(compat_loader *loader)
{
   size_t cached_size = 0;
   char *cached = (char *) vm_read_file(loader->cache_path, &cached_size);
   compat_result *result = &loader->cached;
   result->loaded = cached && compat_parse(&result->list, cached, cached_size);
   snprintf(result->message, sizeof(result->message), "%s",
            result->loaded ? "read" : cached ? "not usable" : "none");
   finish(result);

   result = &loader->downloaded;
   const OSTime start = OSGetSystemTime();
   download in = { malloc(COMPAT_MAX_FILE), 0, &loader->cancelled };
   if (!in.text) {
      snprintf(result->message, sizeof(result->message), "no memory");
   } else if (!is_set(&loader->cancelled) &&
              fetch(&in, result->message, sizeof(result->message))) {
      result->loaded = compat_parse(&result->list, in.text, in.size);
      snprintf(result->message, sizeof(result->message), "%s, %u bytes in %u ms",
               result->loaded ? "read" : "not a list this version knows", (unsigned) in.size,
               (unsigned) OSTicksToMilliseconds(OSGetSystemTime() - start));
      if (result->loaded &&
          (cached_size != in.size || !cached || memcmp(cached, in.text, in.size) != 0)) {
         save(loader->cache_path, in.text, in.size);
      }
   }
   free(in.text);
   free(cached);
   finish(result);
}

static int
loader_main(int argc, void *argv)
{
   (void) argc;
   run(argv);
   return 0;
}

bool
compat_loader_start(compat_loader *loader, const char *cache_path)
{
   snprintf(loader->cache_path, sizeof(loader->cache_path), "%s", cache_path);
   if (!OSCreateThread(&loader->thread, loader_main, 1, (char *) loader,
                       loader->stack + sizeof(loader->stack), sizeof(loader->stack),
                       OSGetThreadPriority(OSGetCurrentThread()) + 2,
                       (OSThreadAttributes) LOADER_CORE)) {
      return false;
   }
   OSSetThreadName(&loader->thread, "tucuxi ratings");
   loader->started = true;
   OSResumeThread(&loader->thread);
   return true;
}

bool
compat_result_ready(const compat_result *result)
{
   return is_set(&result->done);
}

void
compat_loader_stop(compat_loader *loader)
{
   if (!loader->started) {
      return;
   }
   __atomic_store_n(&loader->cancelled, 1u, __ATOMIC_RELEASE);
   int result = 0;
   OSJoinThread(&loader->thread, &result);
   loader->started = false;
}
