// SPDX-License-Identifier: GPL-2.0-only
/* The FEC send path against a model controller.
 *
 * The rings, the headers and the bounce buffers are uncached: the controller sees a
 * write once a barrier has followed it. A descriptor that becomes READY may be seen
 * before any other write since the last barrier, so everything it points to must have
 * been written before one.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { \
	if (!(expr)) { \
		fprintf(stderr, "FEC line %d: %s (frame %u)\n", __LINE__, #expr, frames); \
		exit(1); \
	} \
} while (0)

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t dma_addr_t;
typedef int netdev_tx_t;
#define __iomem

#define BD_SC_WRAP 0x2000
#define BD_ENET_RX_EMPTY 0x8000
#define BD_ENET_TX_READY 0x8000
#define BD_ENET_TX_INTR 0x1000
#define BD_ENET_TX_LAST 0x0800
#define BD_ENET_TX_TC 0x0400
#define BD_ENET_TX_DEF 0x0200
#define BD_ENET_TX_HB 0x0100
#define BD_ENET_TX_LC 0x0080
#define BD_ENET_TX_RL 0x0040
#define BD_ENET_TX_UN 0x0002
#define BD_ENET_TX_CSL 0x0001
#define BD_ENET_TX_STATS 0x0fff
#define BD_ENET_TX_INT 0x40000000
#define BD_ENET_TX_TS 0x20000000
#define BD_ENET_TX_PINS 0x10000000
#define BD_ENET_TX_IINS 0x08000000
#define FEC_TX_BD_FTYPE(x) (((x) & 0xf) << 20)
#define FEC_ENET_TX_FRSIZE 2048
#define TX_RING_SIZE 1024
#define RX_RING_SIZE 512
#define TSO_HEADER_SIZE 256
#define MAX_SKB_FRAGS 17
#define FEC_QUIRK_SWAP_FRAME (1 << 1)
#define FEC_QUIRK_HAS_AVB (1 << 8)
#define FEC_QUIRK_ERR007885 (1 << 9)
#define FEC_MAX_Q 3

struct bufdesc { u16 cbd_datlen, cbd_sc; uint32_t cbd_bufaddr; };
struct bufdesc_ex { struct bufdesc desc; uint32_t cbd_esc, cbd_prot, cbd_bdu, ts; u16 res0[4]; };
struct bufdesc_prop {
	int qid;
	struct bufdesc *base, *last, *cur;
	void *reg_desc_active;
	dma_addr_t dma;
	unsigned short ring_size;
	unsigned char dsize, dsize_log2;
};
enum fec_txbuf_type { FEC_TXBUF_T_SKB, FEC_TXBUF_T_XDP_NDO, FEC_TXBUF_T_XDP_TX };
struct fec_enet_priv_tx_q {
	struct bufdesc_prop bd;
	void *tx_bounce;
	dma_addr_t tx_bounce_dma;
	struct { void *buf_p; enum fec_txbuf_type type; } tx_buf[TX_RING_SIZE];
	unsigned short tx_stop_threshold, tx_wake_threshold;
	struct bufdesc *dirty_tx;
	char *tso_hdrs;
	dma_addr_t tso_hdrs_dma;
};
struct page { void *pp; };
struct fec_enet_priv_rx_q {
	struct bufdesc_prop bd;
	struct { struct page *page; } rx_skb_info[1];
	void *page_pool;
	unsigned int stats[1];
	int xdp_rxq;
};
struct device { int id; };
struct platform_device { struct device dev; };
struct netdev_queue { bool stopped; };
struct fec_enet_private {
	struct platform_device *pdev;
	struct fec_enet_priv_tx_q *tx_queue[FEC_MAX_Q];
	struct fec_enet_priv_rx_q *rx_queue[FEC_MAX_Q];
	unsigned int quirks, num_tx_queues, num_rx_queues, total_tx_ring_size, total_rx_ring_size;
	unsigned long tx_align;
	bool bufdesc_ex, hwts_tx_en;
};
struct net_device {
	struct fec_enet_private priv;
	struct netdev_queue queue;
	struct {
		unsigned long tx_errors, tx_heartbeat_errors, tx_window_errors, tx_aborted_errors;
		unsigned long tx_fifo_errors, tx_carrier_errors, tx_packets, tx_bytes, collisions;
	} stats;
};
struct xdp_frame { int id; };
typedef struct { u8 *p; int len; } skb_frag_t;
struct skb_shared_info { unsigned int nr_frags, gso_size, gso_segs, tx_flags; skb_frag_t frags[MAX_SKB_FRAGS]; };
struct skb_shared_hwtstamps { int id; };
struct sk_buff {
	struct skb_shared_info shared;
	u8 *data, *memory;
	size_t memory_size;
	int headlen, len, ip_summed, tx_flags, hdr_len;
	bool sent;
};
struct tso_t { char *data; int size, segment; unsigned int next_frag_idx; };

/* Model state */
static struct platform_device platform;
static struct net_device net;
static struct fec_enet_private *f = &net.priv;
static struct bufdesc_ex ring[TX_RING_SIZE], seen[TX_RING_SIZE];
static u8 *seen_bounce, *seen_headers;
static unsigned int frames, live_skbs, live_maps, live_allocations, fail_map, fail_allocation, barriers, failed;
static bool active, in_barrier;
static int position;
static struct { u8 *p; int len; bool live; } maps[4096];
static struct { dma_addr_t start; int len; } pending[4096];
static unsigned int pendings;
static struct { u8 *data; int len; struct sk_buff *last_of; bool gso; } expected[8192];
static unsigned int first_expected, last_expected;
static u8 frame[70000];
static int frame_length;

/* Mapped data lies below and above the uncached blocks. */
#define LOW 0x08000000u
#define HEADERS 0x20000000u
#define BOUNCE 0x30000000u
#define HIGH 0x40000000u
#define map_index(a) (((a) - ((a) >= HIGH ? HIGH : LOW)) >> 16)
#define BOUNCE_SIZE (TX_RING_SIZE * FEC_ENET_TX_FRSIZE)
#define HEADERS_SIZE (TX_RING_SIZE * TSO_HEADER_SIZE)

static uint32_t random_state = 1;
static uint32_t rnd(uint32_t n)
{
	random_state ^= random_state << 13;
	random_state ^= random_state >> 17;
	random_state ^= random_state << 5;
	return random_state % n;
}

static bool touches(dma_addr_t a, int alen, dma_addr_t b, int blen)
{
	return a < b + blen && b < a + alen;
}

static void see(void)
{
	struct fec_enet_priv_tx_q *q = f->tx_queue[0];

	for (int i = 0; i < TX_RING_SIZE; i++) {
		struct bufdesc *d = &ring[i].desc, *s = &seen[i].desc;

		if (!(d->cbd_sc & BD_ENET_TX_READY) || s->cbd_sc & BD_ENET_TX_READY)
			continue;
		CHECK(d->cbd_bufaddr == s->cbd_bufaddr);
		CHECK(d->cbd_datlen == s->cbd_datlen);
		CHECK(ring[i].cbd_esc == seen[i].cbd_esc);
		for (unsigned int j = 0; j < pendings; j++)
			CHECK(!touches(d->cbd_bufaddr, d->cbd_datlen, pending[j].start, pending[j].len));
	}
	memcpy(seen, ring, sizeof(ring));
	for (unsigned int j = 0; j < pendings; j++) {
		dma_addr_t a = pending[j].start;

		if (a < BOUNCE)
			memcpy(seen_headers + (a - HEADERS), q->tso_hdrs + (a - HEADERS), pending[j].len);
		else
			memcpy(seen_bounce + (a - BOUNCE), (u8 *)q->tx_bounce + (a - BOUNCE), pending[j].len);
	}
	pendings = 0;
}

/* The controller: sends descriptors in order until one is not READY. */
static void controller(unsigned int count)
{
	while (active && count--) {
		struct bufdesc *d = &seen[position].desc;
		dma_addr_t a = d->cbd_bufaddr;
		const u8 *data;

		if (!(d->cbd_sc & BD_ENET_TX_READY)) {
			/* Only a large TCP packet is handed over piece by piece. */
			CHECK(!frame_length || expected[first_expected % 8192].gso);
			active = false;
			return;
		}
		if (a >= HIGH || a < HEADERS) {
			unsigned int i = map_index(a);

			CHECK(a >= LOW && i < 4096 && maps[i].live && d->cbd_datlen <= maps[i].len);
			CHECK(!(a & f->tx_align));
			data = maps[i].p;
		} else if (a < BOUNCE) {
			CHECK(a + d->cbd_datlen <= HEADERS + HEADERS_SIZE);
			data = seen_headers + (a - HEADERS);
		} else {
			CHECK(a + d->cbd_datlen <= BOUNCE + BOUNCE_SIZE);
			CHECK(!(a & f->tx_align));
			data = seen_bounce + (a - BOUNCE);
		}
		CHECK(frame_length + d->cbd_datlen <= sizeof(frame));
		for (int i = 0; i < d->cbd_datlen; i++)
			frame[frame_length + i] = data[f->quirks & FEC_QUIRK_SWAP_FRAME ? i ^ 3 : i];
		frame_length += d->cbd_datlen;
		if (d->cbd_sc & BD_ENET_TX_LAST) {
			unsigned int e = first_expected++ % 8192;

			CHECK(first_expected <= last_expected);
			CHECK(frame_length == expected[e].len);
			CHECK(!memcmp(frame, expected[e].data, frame_length));
			free(expected[e].data);
			if (expected[e].last_of) {
				CHECK(d->cbd_sc & BD_ENET_TX_INTR && seen[position].cbd_esc & BD_ENET_TX_INT);
				expected[e].last_of->sent = true;
			}
			frame_length = 0;
			frames++;
		}
		d->cbd_sc &= ~BD_ENET_TX_READY;
		ring[position].desc.cbd_sc = d->cbd_sc;
		position = d->cbd_sc & BD_SC_WRAP ? 0 : position + 1;
		CHECK(position < TX_RING_SIZE);
	}
}

static void barrier_seen(void)
{
	barriers++;
	see();
	if (!in_barrier && !rnd(4)) {
		in_barrier = true;
		controller(rnd(8));
		in_barrier = false;
	}
}

static void uncached_write(const void *p, int len)
{
	struct fec_enet_priv_tx_q *q = f->tx_queue[0];
	const u8 *b = p, *bounce = q->tx_bounce, *headers = (u8 *)q->tso_hdrs;

	CHECK(pendings < 4096);
	if (b >= bounce && b < bounce + BOUNCE_SIZE) {
		CHECK((b - bounce) % FEC_ENET_TX_FRSIZE + len <= FEC_ENET_TX_FRSIZE);
		pending[pendings].start = BOUNCE + (b - bounce);
	} else if (b >= headers && b < headers + HEADERS_SIZE) {
		pending[pendings].start = HEADERS + (b - headers);
	} else {
		return;
	}
	pending[pendings++].len = (len + 3) & ~3;
}

static void *driver_memcpy(void *to, const void *from, size_t len)
{
	uncached_write(to, len);
	return memmove(to, from, len);
}

static dma_addr_t dma_map_single(struct device *dev, void *p, int len, int direction)
{
	unsigned int i;

	CHECK(dev == &platform.dev && len > 0);
	if (fail_map && !--fail_map)
		return ~0u;
	/* Cached data only: the uncached buffers must never be flushed. */
	uncached_write(p, 0);
	CHECK(!pendings || pending[pendings - 1].len);
	for (i = 0; maps[i].live; i++)
		CHECK(i < 4095);
	maps[i].p = p;
	maps[i].len = len;
	maps[i].live = true;
	live_maps++;
	return (i & 1 ? LOW : HIGH) + (i << 16) + ((uintptr_t)p & 15);
}

static void dma_unmap_single(struct device *dev, dma_addr_t a, int len, int direction)
{
	unsigned int i = map_index(a);

	CHECK((a >= HIGH || (a >= LOW && a < HEADERS)) && i < 4096 && maps[i].live && maps[i].len == len);
	maps[i].live = false;
	live_maps--;
}

static void free_skb(struct sk_buff *skb)
{
	memset(skb->memory, 0xee, skb->memory_size);
	free(skb->memory);
	free(skb);
	live_skbs--;
}

static void consume_skb(struct sk_buff *skb)
{
	CHECK(skb->sent);
	free_skb(skb);
}

static void *allocate(size_t size)
{
	if (fail_allocation && !--fail_allocation)
		return NULL;
	live_allocations++;
	return calloc(1, size);
}

static void *fec_dma_alloc(struct device *dev, size_t size, dma_addr_t *dma, int gfp)
{
	*dma = size == BOUNCE_SIZE ? BOUNCE : HEADERS;
	CHECK(size == BOUNCE_SIZE || size == HEADERS_SIZE);
	return allocate(size);
}

static void fec_dma_free(struct device *dev, size_t size, void *p, dma_addr_t dma)
{
	CHECK(p && dma == (size == BOUNCE_SIZE ? BOUNCE : HEADERS));
	CHECK(size == BOUNCE_SIZE || size == HEADERS_SIZE);
	live_allocations--;
	free(p);
}

static void release(void *p)
{
	live_allocations -= !!p;
	free(p);
}

static int tso_start(struct sk_buff *skb, struct tso_t *tso)
{
	*tso = (struct tso_t) { .data = (char *)skb->data + skb->hdr_len, .size = skb->headlen - skb->hdr_len };
	if (!tso->size) {
		tso->data = (char *)skb->shared.frags[0].p;
		tso->size = skb->shared.frags[0].len;
		tso->next_frag_idx = 1;
	}
	return skb->hdr_len;
}

static void make_header(u8 *to, const struct sk_buff *skb, int segment, int size)
{
	memcpy(to, skb->data, skb->hdr_len);
	to[16] = size >> 8;
	to[17] = size;
	to[38] = segment;
}

static void tso_build_hdr(struct sk_buff *skb, char *hdr, struct tso_t *tso, int size, bool last)
{
	uncached_write(hdr, skb->hdr_len);
	make_header((u8 *)hdr, skb, tso->segment++, size);
}

static void tso_build_data(struct sk_buff *skb, struct tso_t *tso, int size)
{
	tso->size -= size;
	tso->data += size;
	if (!tso->size && tso->next_frag_idx < skb->shared.nr_frags) {
		tso->data = (char *)skb->shared.frags[tso->next_frag_idx].p;
		tso->size = skb->shared.frags[tso->next_frag_idx++].len;
	}
}

/* The kernel's names */
#define likely(x) (x)
#define unlikely(x) (x)
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define container_of(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
#define READ_ONCE(x) (*(volatile __typeof__(x) *)&(x))
#define fec16_to_cpu(x) (x)
#define fec32_to_cpu(x) (x)
#define cpu_to_fec16(x) (x)
#define cpu_to_fec32(x) (x)
#define swab32s(p) (*(p) = __builtin_bswap32(*(p)))
#define wmb() barrier_seen()
#define rmb() ((void)0)
#define readl(p) ((void)(p), active)
#define writel(v, p) ((void)(p), see(), (void)(active = true))
#define netdev_priv(n) (&(n)->priv)
#define netdev_err(...) ((void)0)
#define net_ratelimit() 0
#define NETDEV_TX_OK 0
#define ENOMEM 12
#define GFP_KERNEL 0
#define DMA_TO_DEVICE 1
#define CHECKSUM_PARTIAL 3
#define SKBTX_HW_TSTAMP 1
#define SKBTX_IN_PROGRESS 4
#define ERR_PTR(e) ((void *)(intptr_t)(e))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define dma_mapping_error(dev, a) ((a) == ~0u)
#define skb_shinfo(s) (&(s)->shared)
#define skb_headlen(s) ((s)->headlen)
#define skb_frag_size(x) ((x)->len)
#define skb_frag_address(x) ((void *)(x)->p)
#define skb_is_gso(s) ((s)->shared.gso_size)
#define skb_tcp_all_headers(s) ((s)->hdr_len)
#define skb_get_queue_mapping(s) 0
#define skb_tx_timestamp(s) ((void)(s))
#define skb_tstamp_tx(s, t) ((void)(t))
#define fec_enet_hwtstamp(fep, stamp, t) ((void)(stamp), (void)(t))
#define fec_enet_clear_csum(s, n) 0
#define tso_count_descs(s) ((s)->shared.gso_segs * 2 + (s)->shared.nr_frags)
#define dev_kfree_skb_any(s) free_skb(s)
#define dev_kfree_skb(s) free_skb(s)
#define XDP_STATS_TOTAL 1
#define xdp_rxq_info_is_reg(x) (*(x))
#define xdp_rxq_info_unreg(x) (*(x) = 0)
#define page_pool_put_full_page(pool, page, direct) ((void)(page))
#define page_pool_destroy(pool) ((void)(pool))
#define napi_consume_skb(s, budget) consume_skb(s)
#define xdp_return_frame(x) ((void)(x))
#define xdp_return_frame_rx_napi(x) ((void)(x))
#define page_pool_put_page(pool, page, size, direct) ((void)(page))
#define netdev_get_tx_queue(n, q) (&(n)->queue)
#define netif_tx_stop_queue(q) ((q)->stopped = true)
#define netif_tx_wake_queue(q) ((q)->stopped = false)
#define netif_tx_queue_stopped(q) ((q)->stopped)
#define kzalloc(size, gfp) allocate(size)
#define kfree(p) release(p)
#undef memcpy
#define memcpy(to, from, len) driver_memcpy(to, from, len)
#include "fec-under-test.h"
#undef memcpy

static struct sk_buff *new_skb(bool gso)
{
	struct sk_buff *skb = calloc(1, sizeof(*skb));
	int nr = rnd(3) ? rnd(4) : rnd(MAX_SKB_FRAGS + 1), payload = 0, segment = 0;
	u8 *p, *all;

	skb->hdr_len = 54;
	skb->headlen = gso ? 54 + rnd(3) * rnd(700) : 14 + rnd(1501);
	if (gso && skb->headlen == 54 && !nr)
		nr = 1;
	skb->shared.nr_frags = nr;
	for (int i = 0; i < nr; i++)
		skb->shared.frags[i].len = gso ? 1 + rnd(65000 / nr) : 1 + rnd(1500 / nr);
	skb->memory_size = 66000 + 2000 + 20 * 32;
	skb->memory = p = malloc(skb->memory_size);
	for (size_t i = 0; i + 4 <= skb->memory_size; i += 4)
		*(uint32_t *)(p + i) = rnd(~0u);
	p = (u8 *)(((uintptr_t)p + 15) & ~(uintptr_t)15);
	skb->data = p + (rnd(4) ? rnd(16) : 0);
	p += ((skb->headlen + 15) & ~15) + 16;
	skb->len = skb->headlen;
	for (int i = 0; i < nr; i++) {
		skb->shared.frags[i].p = p + (rnd(2) ? rnd(16) : 0);
		p += ((skb->shared.frags[i].len + 15) & ~15) + 16;
		skb->len += skb->shared.frags[i].len;
	}
	skb->ip_summed = rnd(2) ? CHECKSUM_PARTIAL : 0;
	if (gso) {
		skb->shared.gso_size = 536 + rnd(913);
		skb->shared.gso_segs = (skb->len - 54 + skb->shared.gso_size - 1) / skb->shared.gso_size;
	}

	/* What must leave the controller */
	all = malloc(skb->len);
	memcpy(all, skb->data, skb->headlen);
	payload = skb->headlen;
	for (int i = 0; i < nr; i++) {
		memcpy(all + payload, skb->shared.frags[i].p, skb->shared.frags[i].len);
		payload += skb->shared.frags[i].len;
	}
	if (!gso) {
		expected[last_expected % 8192].data = all;
		expected[last_expected % 8192].len = skb->len;
		expected[last_expected % 8192].gso = false;
		expected[last_expected++ % 8192].last_of = skb;
	} else {
		for (int done = 54; done < skb->len; segment++) {
			int size = min_t(int, skb->shared.gso_size, skb->len - done);
			u8 *one = malloc(54 + size);

			make_header(one, skb, segment, size);
			memcpy(one + 54, all + done, size);
			done += size;
			expected[last_expected % 8192].data = one;
			expected[last_expected % 8192].len = 54 + size;
			expected[last_expected % 8192].gso = true;
			expected[last_expected++ % 8192].last_of = done == skb->len ? skb : NULL;
		}
		free(all);
	}
	live_skbs++;
	return skb;
}

static void forget_expected(unsigned int from)
{
	while (last_expected != from)
		free(expected[--last_expected % 8192].data);
}

static void restart(void)
{
	/* As fec_restart() does: the controller stands still, then the ring starts anew. */
	see();
	fec_enet_bd_init(&net);
	memcpy(seen, ring, sizeof(ring));
	pendings = 0;
	net.queue.stopped = active = false;
	position = frame_length = 0;
	forget_expected(first_expected);
	CHECK(!live_maps && !live_skbs);
}

/* Everything that was handed over leaves, and everything is released. */
static void drain(void)
{
	for (int i = 0; i < 3; i++) {
		controller(5000);
		fec_enet_tx_queue(&net, 0, 8);
	}
	CHECK(first_expected == last_expected && !live_skbs && !live_maps);
}

static void open_queue(void)
{
	struct fec_enet_priv_tx_q *q;

	f->num_rx_queues = 1;
	CHECK(!fec_enet_alloc_queue(&net));
	f->num_rx_queues = 0;
	q = f->tx_queue[0];
	q->bd.base = &ring[0].desc;
	q->bd.last = &ring[TX_RING_SIZE - 1].desc;
	q->bd.dsize = sizeof(ring[0]);
	q->bd.dsize_log2 = 5;
	CHECK(sizeof(ring[0]) == 32 && q->bd.ring_size == TX_RING_SIZE);
	CHECK(!fec_enet_alloc_txq_buffers(&net, 0));
	restart();
}

static void close_queue(void)
{
	restart();
	f->num_rx_queues = 1;
	fec_enet_free_queue(&net);
	f->num_rx_queues = 0;
	memset(f->tx_queue, 0, sizeof(f->tx_queue));
	memset(f->rx_queue, 0, sizeof(f->rx_queue));
	CHECK(!live_allocations);
}

static void send_many(unsigned int quirks, unsigned int count)
{
	f->quirks = quirks;
	open_queue();
	for (unsigned int i = 0; i < count; i++) {
		struct fec_enet_priv_tx_q *q = f->tx_queue[0];

		if (!net.queue.stopped && rnd(3)) {
			bool failing = !rnd(200);
			struct sk_buff *skb;

			if (failing)
				drain();
			skb = new_skb(!failing && !(quirks & FEC_QUIRK_SWAP_FRAME) && !rnd(3));
			CHECK(fec_enet_get_free_txdesc_num(q) > (int)tso_count_descs(skb));
			fail_map = failing ? 1 + rnd(1 + skb->shared.nr_frags) : 0;
			CHECK(!fec_enet_start_xmit(skb, &net));
			if (failing && !fail_map) {
				/* A buffer that cannot be mapped: nothing may be sent or kept.
				 * The driver leaves the released addresses in the ring, as it
				 * always has, so start with a clean one.
				 */
				CHECK(!live_skbs && !live_maps);
				failed++;
				CHECK(!fec_enet_alloc_txq_buffers(&net, 0));
				restart();
			}
			fail_map = 0;
			CHECK(active || (failing && !live_skbs));	/* the controller was started */
		}
		if (rnd(2))
			controller(rnd(300));
		if (net.queue.stopped || !rnd(4)) {
			controller(net.queue.stopped ? 2000 : 0);
			fec_enet_tx_queue(&net, 0, 8);
		}
		if (!rnd(3000))
			restart();
	}
	drain();
	/* Closed and opened again: the block stays, and nothing else is left. */
	{
		unsigned int allocations = live_allocations;

		fec_enet_free_buffers(&net);
		CHECK(live_allocations == allocations && f->tx_queue[0]->tx_bounce);
		CHECK(!fec_enet_alloc_txq_buffers(&net, 0));
		restart();
	}
	close_queue();
}

int main(void)
{
	seen_bounce = calloc(1, BOUNCE_SIZE);
	seen_headers = calloc(1, HEADERS_SIZE);
	f->pdev = &platform;
	f->num_tx_queues = 1;
	f->tx_align = 0xf;
	f->bufdesc_ex = true;

	/* Each allocation of the queues fails once. */
	for (unsigned int i = 1; ; i++) {
		int ret;

		f->num_rx_queues = 1;
		fail_allocation = i;
		ret = fec_enet_alloc_queue(&net);
		if (!ret) {
			CHECK(i == 5);
			fail_allocation = 0;
			fec_enet_free_queue(&net);
		} else {
			CHECK(ret == -ENOMEM);
		}
		CHECK(!live_allocations);
		memset(f->tx_queue, 0, sizeof(f->tx_queue));
		memset(f->rx_queue, 0, sizeof(f->rx_queue));
		if (!ret)
			break;
	}
	f->num_rx_queues = 0;

	send_many(0, 40000);
	send_many(FEC_QUIRK_ERR007885, 10000);
	send_many(FEC_QUIRK_SWAP_FRAME, 10000);
	free(seen_bounce);
	free(seen_headers);
	CHECK(failed > 20);
	printf("FEC send path: %u frames left as they were handed over, %u barriers, %u failed mappings\n",
	       frames, barriers, failed);
	return 0;
}
