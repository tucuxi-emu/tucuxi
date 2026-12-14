/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "wii/pqueue.h"

#include <string.h>

static bool
less(const wii_pqueue_item *left, const wii_pqueue_item *right)
{
   if (left->priority != right->priority) {
      return left->priority < right->priority;
   }
   return left->sequence < right->sequence;
}

static void
swap(wii_pqueue_item *left, wii_pqueue_item *right)
{
   const wii_pqueue_item temporary = *left;
   *left = *right;
   *right = temporary;
}

static void
sift_up(wii_pqueue *queue, size_t index)
{
   while (index > 0) {
      const size_t parent = (index - 1) / 2;
      if (!less(&queue->items[index], &queue->items[parent])) {
         break;
      }
      swap(&queue->items[index], &queue->items[parent]);
      index = parent;
   }
}

static void
sift_down(wii_pqueue *queue, size_t index)
{
   for (;;) {
      const size_t left = index * 2 + 1;
      const size_t right = left + 1;
      size_t smallest = index;

      if (left < queue->size && less(&queue->items[left], &queue->items[smallest])) {
         smallest = left;
      }
      if (right < queue->size && less(&queue->items[right], &queue->items[smallest])) {
         smallest = right;
      }
      if (smallest == index) {
         return;
      }
      swap(&queue->items[index], &queue->items[smallest]);
      index = smallest;
   }
}

bool
wii_pqueue_init(wii_pqueue *queue, wii_pqueue_item *storage, size_t capacity)
{
   if (!queue || !storage || capacity == 0) {
      return false;
   }

   memset(queue, 0, sizeof(*queue));
   queue->items = storage;
   queue->capacity = capacity;
   return true;
}

bool
wii_pqueue_push(wii_pqueue *queue, uint32_t priority, uint32_t payload)
{
   if (!queue || queue->size >= queue->capacity) {
      return false;
   }

   wii_pqueue_item *item = &queue->items[queue->size];
   item->priority = priority;
   item->sequence = queue->next_sequence++;
   item->payload = payload;

   sift_up(queue, queue->size);
   queue->size++;
   return true;
}

bool
wii_pqueue_pop(wii_pqueue *queue, uint32_t *payload)
{
   if (!queue || queue->size == 0) {
      return false;
   }

   if (payload) {
      *payload = queue->items[0].payload;
   }

   queue->size--;
   if (queue->size > 0) {
      queue->items[0] = queue->items[queue->size];
      sift_down(queue, 0);
   }
   return true;
}

bool
wii_pqueue_peek(const wii_pqueue *queue, uint32_t *payload)
{
   if (!queue || queue->size == 0) {
      return false;
   }
   if (payload) {
      *payload = queue->items[0].payload;
   }
   return true;
}

size_t
wii_pqueue_size(const wii_pqueue *queue)
{
   return queue ? queue->size : 0;
}
