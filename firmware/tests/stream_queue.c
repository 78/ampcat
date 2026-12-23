#include <assert.h>
#include "../app/stream_queue.h"

static stream_queue_t queue;
static uint16_t slots[2];

static void produce(void)
{
    assert(stream_writable(&queue));
    slots[queue.write_idx] = queue.seq++;
    stream_publish(&queue);
}

static uint16_t consume(void)
{
    const uint8_t idx = queue.read_idx;
    assert(queue.ready[idx]);
    uint16_t seq = slots[idx];
    stream_release(&queue);
    return seq;
}

int main(void)
{
    produce();
    assert(consume() == 0);

    /* Slot 1 is older than slot 0. An index-ordered scan would send 2, 1. */
    produce();
    produce();
    for (int i = 0; i < 100; ++i) assert(!stream_writable(&queue));
    assert(consume() == 1);
    produce();
    assert(consume() == 2);
    assert(consume() == 4); /* one gap marker, regardless of overrun length */

    /* A stop during backpressure must not leak stale packets on restart. */
    produce();
    produce();
    assert(!stream_writable(&queue));
    uint16_t seq = queue.seq;
    stream_queue_reset(&queue);
    assert(!queue.ready[0] && !queue.ready[1] && !queue.in_gap);
    produce();
    assert(consume() == seq);

    queue.seq = UINT16_MAX;
    produce();
    produce();
    assert(consume() == UINT16_MAX);
    assert(consume() == 0);
}
