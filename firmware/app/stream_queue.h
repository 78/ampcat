#ifndef AMPCAT_STREAM_QUEUE_H
#define AMPCAT_STREAM_QUEUE_H

#include <stdint.h>
#include <stdatomic.h>

/* Single producer (DMA ISR), single consumer (main loop). The USB driver
 * copies a packet into its own DMA buffer before the consumer releases it. */
typedef struct {
    atomic_uchar ready[2];
    uint8_t write_idx;
    uint8_t read_idx;
    uint8_t in_gap;
    uint16_t seq;
} stream_queue_t;

/* Caller masks interrupts. Preserve the sequence across stop/start. */
static inline void stream_queue_reset(stream_queue_t *q)
{
    q->ready[0] = q->ready[1] = 0;
    q->read_idx = q->write_idx = q->in_gap = 0;
}

static inline int stream_writable(stream_queue_t *q)
{
    if (q->ready[q->write_idx]) {
        /* One missing sequence number flags one contiguous overrun. */
        if (!q->in_gap) ++q->seq;
        q->in_gap = 1;
        return 0;
    }
    q->in_gap = 0;
    return 1;
}

static inline void stream_publish(stream_queue_t *q)
{
    q->ready[q->write_idx] = 1;
    q->write_idx ^= 1u;
}

static inline void stream_release(stream_queue_t *q)
{
    q->ready[q->read_idx] = 0;
    q->read_idx ^= 1u;
}

#endif
