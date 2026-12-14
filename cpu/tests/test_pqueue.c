/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "test.h"

#include "wii/pqueue.h"

WII_TEST(pqueue_orders_by_priority)
{
   wii_pqueue_item storage[8];
   wii_pqueue queue;
   WII_CHECK(wii_pqueue_init(&queue, storage, 8));

   WII_CHECK(wii_pqueue_push(&queue, 3, 30));
   WII_CHECK(wii_pqueue_push(&queue, 1, 10));
   WII_CHECK(wii_pqueue_push(&queue, 2, 20));

   uint32_t value = 0;
   WII_CHECK(wii_pqueue_pop(&queue, &value));
   WII_CHECK_U32(value, 10);
   WII_CHECK(wii_pqueue_pop(&queue, &value));
   WII_CHECK_U32(value, 20);
   WII_CHECK(wii_pqueue_pop(&queue, &value));
   WII_CHECK_U32(value, 30);
   WII_CHECK(!wii_pqueue_pop(&queue, &value));
}

WII_TEST(pqueue_equal_priority_is_fifo)
{
   wii_pqueue_item storage[4];
   wii_pqueue queue;
   WII_CHECK(wii_pqueue_init(&queue, storage, 4));

   WII_CHECK(wii_pqueue_push(&queue, 1, 100));
   WII_CHECK(wii_pqueue_push(&queue, 1, 101));
   WII_CHECK(wii_pqueue_push(&queue, 1, 102));

   uint32_t value = 0;
   WII_CHECK(wii_pqueue_pop(&queue, &value));
   WII_CHECK_U32(value, 100);
   WII_CHECK(wii_pqueue_pop(&queue, &value));
   WII_CHECK_U32(value, 101);
   WII_CHECK(wii_pqueue_pop(&queue, &value));
   WII_CHECK_U32(value, 102);
}

WII_TEST(pqueue_capacity_and_peek)
{
   wii_pqueue_item storage[2];
   wii_pqueue queue;
   WII_CHECK(wii_pqueue_init(&queue, storage, 2));

   WII_CHECK(wii_pqueue_push(&queue, 5, 50));
   WII_CHECK(wii_pqueue_push(&queue, 1, 10));
   WII_CHECK(!wii_pqueue_push(&queue, 0, 0));

   uint32_t value = 0;
   WII_CHECK(wii_pqueue_peek(&queue, &value));
   WII_CHECK_U32(value, 10);
   WII_CHECK_U32((uint32_t) wii_pqueue_size(&queue), 2u);

   WII_CHECK(wii_pqueue_pop(&queue, &value));
   WII_CHECK_U32(value, 10);
   WII_CHECK(wii_pqueue_push(&queue, 0, 0));
   WII_CHECK(wii_pqueue_peek(&queue, &value));
   WII_CHECK_U32(value, 0);
}

WII_TEST(pqueue_empty)
{
   wii_pqueue_item storage[2];
   wii_pqueue queue;
   WII_CHECK(wii_pqueue_init(&queue, storage, 2));
   WII_CHECK(!wii_pqueue_peek(&queue, NULL));
   WII_CHECK(!wii_pqueue_pop(&queue, NULL));
   WII_CHECK_U32((uint32_t) wii_pqueue_size(&queue), 0u);
}
