// FinalBurn Neo - PlayStation GPU (CXD8514Q / CXD8561Q / CXD8654Q)
// Software rasteriser: polygons (flat/gouraud, textured), rectangles,
// lines/polylines, VRAM fills/copies/transfers, semi-transparency, mask bits,
// dithering, texture windows and the "type 2" register layout with 2MB VRAM
// used by Namco System 12.

#include "psx_internal.h"
#define THREADY_NO_GLOBAL
#include "thready.h"

// the queue's atomics: std::atomic where there is C++11, else the same few
// operations by hand (C++98 compilers, such as the old MinGW of the XP builds)
#if (__cplusplus >= 201103L) || (defined(_MSC_VER) && _MSC_VER >= 1700)
#include <atomic>
#define GQ_ATOMIC(t)	std::atomic<t>
#define GQ_RELAXED		std::memory_order_relaxed
#define GQ_ACQUIRE		std::memory_order_acquire
#define GQ_RELEASE		std::memory_order_release
#else
enum gq_order { GQ_RELAXED, GQ_ACQUIRE, GQ_RELEASE, GQ_SEQ_CST };

#if defined(__i386__) || defined(__x86_64__) || defined(_M_IX86) || defined(_M_X64)
// x86 loads and stores already have acquire / release ordering
#if defined(_MSC_VER)
#include <intrin.h>
#define GQ_FENCE()		_ReadWriteBarrier()
#else
#define GQ_FENCE()		__asm__ __volatile__("" ::: "memory")
#endif
#else
#define GQ_FENCE()		__sync_synchronize()
#endif

template <typename T> struct gq_atomic {
	volatile T v;
	gq_atomic() : v(0) {}
	gq_atomic(T x) : v(x) {}

	static void full_fence() {
#if defined(_WIN32)
		static volatile LONG f;
		InterlockedExchange((LONG *)&f, 0);
#else
		__sync_synchronize();
#endif
	}
	T load(gq_order o = GQ_SEQ_CST) const {
		T r = v;
		if (o != GQ_RELAXED) GQ_FENCE();
		return r;
	}
	void store(T x, gq_order o = GQ_SEQ_CST) {
		if (o != GQ_RELAXED) GQ_FENCE();
		v = x;
		if (o == GQ_SEQ_CST) full_fence();
	}
	bool compare_exchange_strong(T &expect, T desired) {
#if defined(_WIN32)
		T old = (T)InterlockedCompareExchange((LONG *)&v, (LONG)desired, (LONG)expect);
#else
		T old = __sync_val_compare_and_swap(&v, expect, desired);
#endif
		if (old == expect) return true;
		expect = old;
		return false;
	}
};
#define GQ_ATOMIC(t)	gq_atomic<t>
#endif

// GPU flavour: 2 = CXD8561Q / CXD8654Q (the usual one), 1 = CXD8538Q (Namco
// System 11 COH-100), whose texture page, drawing area / offset and display
// start fields are laid out differently, and which can read 4 / 8 bit textures
// stored interleaved. Type 1 texture pages are converted to the type 2 layout
// as they come in (the interleave flag moved to bit 14, unused by type 2), so
// the drawing code only knows type 2; the status register keeps the raw type 1
// bits, which the games read back to tell which GPU they run on.
static INT32 gpu_type = 2;

// type 1 texture page: tx 0-3, ty 5-6 (256 line units), abr 7-8, tp 9-10, ti 13
static inline UINT32 gpu_fix_tpage(UINT32 t)
{
	if (gpu_type != 1) return t;
	return (t & 0x0f) | (((t >> 5) & 1) << 4) | (((t >> 6) & 1) << 11) | (((t >> 7) & 3) << 5) | (((t >> 9) & 3) << 7) | (((t >> 13) & 1) << 14);
}

// y of the drawing area (E3 / E4) and of the display start (GP1 05)
static inline INT32 gpu_area_y(UINT32 w) { return (gpu_type == 1) ? ((w >> 12) & 1023) : ((w >> 10) & 1023); }
// y of the drawing offset (E5), before sign extension
static inline UINT32 gpu_offset_y(UINT32 w) { return (gpu_type == 1) ? (w >> 12) : (w >> 11); }

// texture page bits of the status register (type 1: the raw value)
static inline UINT32 gpu_status_tpage(UINT32 status, UINT32 raw, UINT32 tpage, INT32 from_e1)
{
	if (gpu_type == 1) return (status & 0xffffe000) | (raw & 0x1fff);
	if (from_e1) return (status & 0xffff7800) | (tpage & 0x7ff) | ((tpage & 0x800) << 4);
	return (status & 0xffff7e00) | (tpage & 0x1ff) | ((tpage & 0x800) << 4);
}

// texture page from the status register bits
static inline UINT32 gpu_tpage_from_status(UINT32 status)
{
	if (gpu_type == 1) return gpu_fix_tpage(status & 0x1fff);
	return (status & 0x1ff) | ((status >> 4) & 0x800);
}

void PsxGpuSetType(INT32 type)
{
	gpu_type = (type == 1) ? 1 : 2;
}

static UINT16 *vram = NULL;
static INT32 vram_lines = 1024;
static INT32 vram_ymask = 1023;

// With the threaded renderer, GP0 words are queued and drawn by a second
// thread. The status register (texture page bits, mask bits, IRQ flag) is
// then kept by the queueing side, so the command execution leaves it alone.
static INT32 gpu_threaded = 0;

#if !defined(PSX_GPU_NO_SIMD) && (defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#include <emmintrin.h>
#define PSX_GPU_SIMD 1
#endif

namespace psxgpu_w0 {
#include "psx_gpu_draw.h"
}
namespace psxgpu_w1 {
#include "psx_gpu_draw.h"
}

// the engine the CPU side talks to (and the one that draws when unthreaded)
static psxgpu_w0::gpu_state &gpu = psxgpu_w0::gpu;
using psxgpu_w0::gp0_exec;
using psxgpu_w0::set_tpage;
using psxgpu_w0::command_length;
using psxgpu_w0::transfer_read_pixel;
using psxgpu_w0::vertex;
using psxgpu_w0::VRAM;

// ---------------------------------------------------------------------------
// threaded renderer: GP0 words go into a queue that one or two drawing
// threads (FBNeo's thready) work through, in order, while the CPUs carry on.
// With two threads each one runs every command but only writes its own VRAM
// rows (even / odd), so they split the drawing work about evenly. Anything
// that needs the drawing state or VRAM (GP1 resets / info, GPUREAD, VRAM to
// CPU transfers, the screen output, save states) waits for the queue to empty
// first, so the result is exactly the same as drawing straight away.
//
// Two threads only have to wait for each other where a command reads VRAM
// (textures, CLUTs, copy sources) that the other one writes: the queueing side
// tracks the areas queued commands read and write, and tells the threads
// through gq_ev[] where they must let the other one catch up first. Commands
// that read what they write themselves are drawn whole by the first thread.

#define GQ_SIZE		(1 << 20)		// queue entries (words), a power of 2
#define GQ_MASK		(GQ_SIZE - 1)
#define GQ_PUBLISH	64				// words written before the drawing threads are told
#define GQ_EVENTS	4096			// a power of 2
#define GQ_WAKE		512				// words waiting before an idle drawing thread is woken in mid-stream
#define GQ_LINGER	2048			// polls of an empty queue before a drawing thread goes to sleep

static UINT32 *gq_ring = NULL;
static GQ_ATOMIC(UINT32) gq_head(0);		// written by the queueing side
static UINT32 gq_wr;						// queueing side: next free entry
static UINT32 gq_safe;						// queueing side: end of the last complete command (published up to here)
static INT32 gq_workers = 1;				// drawing threads in use
static INT32 gq_w1_stale = 0;				// the second engine's state must be copied from the first

static threadystruct gq_thread[2];
static GQ_ATOMIC(UINT32) gq_tail[2];		// written by each drawing thread: words done
static GQ_ATOMIC(INT32) gq_running[2];		// the drawing thread is working through the queue
static INT32 gq_started[2];					// queueing side: a thready job may still be returning

// waits between the two drawing threads, in queue order
struct gq_event {
	UINT32 pos;			// before running the word at pos ...
	UINT32 need;		// ... the other thread must have done this many words
	UINT32 end;			// exclusive command: [pos, end) is drawn whole by thread 0
	INT32 excl;
};
static gq_event gq_ev[GQ_EVENTS];
static GQ_ATOMIC(UINT32) gq_ev_head(0);		// written by the queueing side
static GQ_ATOMIC(UINT32) gq_ev_done[2];		// written by each drawing thread

// drawing thread side
static struct {
	UINT32 ev;			// next event to look at
	INT32 excl;			// inside an exclusive command
	UINT32 excl_end;
	INT32 saved_skip;
} gq_wk[2];

// the queueing side's view of the command stream (where commands start and end)
static struct {
	UINT32 cmd[16];
	INT32 cmd_len, cmd_need;
	INT32 pl_active;
	INT32 xfer_words;
	INT32 clip_x1, clip_y1, clip_x2, clip_y2;
	INT32 set_mask;
	INT32 read_active;		// a VRAM to CPU transfer has been started
	UINT32 tpage;			// texture page (E1 / last textured polygon)
	UINT32 texwin;			// E2 texture window
	INT32 flip;				// E1 rectangle flips
} gm;

static UINT32 gq_done_seen;		// queueing side: gq_done() when last looked (only ever behind: safe)

// VRAM to CPU with the drawing threads: the area is copied out as soon as the
// commands writing there are done (the threads carry on with the rest of the
// queue meanwhile) and GPUREAD reads it from the copy
static UINT16 *gr_buf = NULL;
static INT32 gr_active, gr_pos, gr_len;
static INT32 gr_w;

static void gr_start(INT32 x, INT32 y, INT32 w, INT32 h, INT32 pos)
{
	for (INT32 yy = 0; yy < h; yy++)
		for (INT32 xx = 0; xx < w; xx++)
			gr_buf[yy * w + xx] = *VRAM(x + xx, y + yy);
	gr_w = w;
	gr_len = w * h;
	gr_pos = pos;
	gr_active = (gr_pos < gr_len);
	if (gr_active) gpu.status |= 1 << 27;
}

static inline UINT32 gq_done()		// words done by every drawing thread
{
	UINT32 t = gq_tail[0].load(GQ_ACQUIRE);
	if (gq_workers > 1) {
		UINT32 t1 = gq_tail[1].load(GQ_ACQUIRE);
		if ((INT32)(t1 - t) < 0) t = t1;
	}
	return gq_done_seen = t;
}

static inline INT32 gq_later(UINT32 a, UINT32 b) { return (INT32)(a - b) > 0; }

// VRAM areas that queued commands may still write / read: rect (inclusive)
// and the queue position just past the last word of the commands doing it
struct gq_area { UINT32 end; INT32 x0, y0, x1, y1; };
#define GQ_AREAS	256
struct gq_area_list {
	gq_area a[GQ_AREAS];
	INT32 n;
};
static gq_area_list gq_writes, gq_reads;

static void gq_drop_done_areas(gq_area_list *l)
{
	const UINT32 t = gq_done_seen;
	INT32 n = 0;
	for (INT32 i = 0; i < l->n; i++)
		if (gq_later(l->a[i].end, t)) l->a[n++] = l->a[i];
	l->n = n;
}

// x, y, w, h as the commands give them; wrapping areas become whole rows / columns
static void gq_rect(INT32 x, INT32 y, INT32 w, INT32 h, gq_area *r)
{
	INT32 x0 = x, x1 = x + w - 1, y0 = y, y1 = y + h - 1;
	if (x0 < 0 || x1 > 1023) { x0 = 0; x1 = 1023; }
	if (y0 < 0 || y1 >= vram_lines) { y0 = 0; y1 = vram_lines - 1; }
	r->x0 = x0; r->y0 = y0; r->x1 = x1; r->y1 = y1;
}

static inline INT32 gq_overlap(const gq_area *a, const gq_area *b)
{
	return a->x0 <= b->x1 && b->x0 <= a->x1 && a->y0 <= b->y1 && b->y0 <= a->y1;
}

static void gq_add(gq_area_list *l, const gq_area *r, UINT32 end)
{
	// joined to an area it touches (same texture page, drawing area, ...): the list stays short
	for (INT32 i = l->n - 1; i >= 0; i--) {
		gq_area *a = &l->a[i];
		if (a->x0 <= r->x1 + 1 && r->x0 <= a->x1 + 1 && a->y0 <= r->y1 + 1 && r->y0 <= a->y1 + 1) {
			if (r->x0 < a->x0) a->x0 = r->x0;
			if (r->y0 < a->y0) a->y0 = r->y0;
			if (r->x1 > a->x1) a->x1 = r->x1;
			if (r->y1 > a->y1) a->y1 = r->y1;
			a->end = end;
			return;
		}
	}
	if (l->n == GQ_AREAS) gq_drop_done_areas(l);
	if (l->n == GQ_AREAS) {
		// still full: fold into the last one (bigger is always safe)
		gq_area *a = &l->a[l->n - 1];
		if (r->x0 < a->x0) a->x0 = r->x0;
		if (r->y0 < a->y0) a->y0 = r->y0;
		if (r->x1 > a->x1) a->x1 = r->x1;
		if (r->y1 > a->y1) a->y1 = r->y1;
		a->end = end;
		return;
	}
	gq_area *a = &l->a[l->n++];
	*a = *r;
	a->end = end;
}

static inline void gq_add_area(INT32 x, INT32 y, INT32 w, INT32 h, UINT32 end)
{
	if (w <= 0 || h <= 0) return;
	gq_area r;
	gq_rect(x, y, w, h, &r);
	gq_add(&gq_writes, &r, end);
}

// latest end of the queued commands in l touching r (or 'need' if none is later)
static UINT32 gq_last_touching(gq_area_list *l, const gq_area *r, UINT32 need)
{
	for (INT32 i = 0; i < l->n; i++)
		if (gq_later(l->a[i].end, need) && gq_overlap(&l->a[i], r)) need = l->a[i].end;
	return need;
}

// primitives only write inside the drawing area
static inline void gq_draw_rect(gq_area *r)
{
	if (gm.clip_y2 >= vram_lines) gq_rect(0, 0, 1024, vram_lines, r);	// rows wrap
	else gq_rect(gm.clip_x1, gm.clip_y1, gm.clip_x2 - gm.clip_x1 + 1, gm.clip_y2 - gm.clip_y1 + 1, r);
}

static inline void gq_add_draw_area()
{
	gq_area r;
	gq_draw_rect(&r);
	gq_add(&gq_writes, &r, gq_wr);
}

// could anything still queued write inside this rect?
static INT32 gq_area_busy(INT32 x0, INT32 y0, INT32 x1, INT32 y1)
{
	gq_done();
	gq_drop_done_areas(&gq_writes);
	gq_area r;
	r.x0 = x0; r.y0 = y0; r.x1 = x1; r.y1 = y1;
	for (INT32 i = 0; i < gq_writes.n; i++)
		if (gq_overlap(&gq_writes.a[i], &r)) return 1;
	return 0;
}

static void gq_yield()
{
#if (THREADY == THREADY_WINDOWS) || (THREADY == THREADY_WINDOWSVC)
	Sleep(0);
#elif (THREADY == THREADY_PTHREAD) || (THREADY == THREADY_PTHREADAPL)
	sched_yield();	// (sched.h comes with pthread.h)
#endif
}

static inline void gq_relax()
{
#if defined(_MSC_VER)
	YieldProcessor();
#elif defined(__i386__) || defined(__x86_64__)
	__asm__ __volatile__("pause");
#endif
}

// drawing thread: until the other thread has done 'need' words
static inline void gq_wait_for(INT32 other, UINT32 need)
{
	for (INT32 i = 0; gq_later(need, gq_tail[other].load(GQ_ACQUIRE)); i++) {
		if (i < 1024) gq_relax();
		else gq_yield();
	}
}

template <INT32 K> static inline INT32 &gq_skip() { return K ? psxgpu_w1::skip_rows : psxgpu_w0::skip_rows; }
template <INT32 K> static inline void gq_exec(UINT32 d) { if (K) psxgpu_w1::gp0_exec(d); else psxgpu_w0::gp0_exec(d); }

// drawing thread K: run queue words t .. h
template <INT32 K> static UINT32 gq_run(UINT32 t, const UINT32 h)
{
	for (;;) {
		if (gq_wk[K].excl && t == gq_wk[K].excl_end) {
			gq_skip<K>() = gq_wk[K].saved_skip;
			gq_wk[K].excl = 0;
			if (K) {
				gq_tail[K].store(t, GQ_RELEASE);
				gq_wait_for(0, t);		// thread 0 drew it: wait for the result
			}
		}
		if (t == h) return t;

		UINT32 lim = h;
		if (gq_wk[K].excl && gq_later(lim, gq_wk[K].excl_end)) lim = gq_wk[K].excl_end;

		const UINT32 et = gq_wk[K].ev;
		if (et != gq_ev_head.load(GQ_ACQUIRE)) {
			const gq_event *e = &gq_ev[et & (GQ_EVENTS - 1)];
			if (!gq_later(e->pos, t)) {
				gq_tail[K].store(t, GQ_RELEASE);		// (the other thread may be waiting for us)
				gq_wait_for(K ^ 1, e->need);
				if (e->excl) {
					gq_wk[K].saved_skip = gq_skip<K>();
					gq_wk[K].excl = 1;
					gq_wk[K].excl_end = e->end;
					if (K == 0) {
						gq_wait_for(1, t);		// everything before it done by both
						gq_skip<K>() = 0;
					} else {
						gq_skip<K>() = 3;		// parse it, draw nothing
					}
				}
				gq_wk[K].ev = et + 1;
				gq_ev_done[K].store(et + 1, GQ_RELEASE);
				continue;
			}
			if (gq_later(lim, e->pos)) lim = e->pos;
		}

		// progress is published now and then: before waiting and at the end of a run at the latest
		while (t != lim) {
			gq_exec<K>(gq_ring[t++ & GQ_MASK]);
			if ((t & 63) == 0) gq_tail[K].store(t, GQ_RELEASE);
		}
		gq_tail[K].store(t, GQ_RELEASE);
	}
}

// drawing thread K: work through the queue until it's empty
template <INT32 K> static void gq_job()
{
	for (;;) {
		UINT32 t = gq_tail[K].load(GQ_RELAXED);
		UINT32 h = gq_head.load(GQ_ACQUIRE);
		for (;;) {
			while (t != h) {
				t = gq_run<K>(t, h);
				h = gq_head.load(GQ_ACQUIRE);
			}
			// two threads: more usually follows soon (the rest of a DMA), and
			// sleeping and being woken for every bit of it costs more
			for (INT32 i = 0; gq_workers > 1 && i < GQ_LINGER && h == t; i++) {
				gq_relax();
				h = gq_head.load(GQ_ACQUIRE);
			}
			if (h == t) break;
		}
		gq_running[K].store(0);
		if (gq_head.load() == t) break;
		// more arrived while signing off: carry on unless the queueing side restarts us
		INT32 z = 0;
		if (!gq_running[K].compare_exchange_strong(z, 1)) break;
	}
}

static void gq_wake(INT32 k, INT32 force)
{
	if (gq_running[k].load() == 0 && (force || gq_safe - gq_tail[k].load(GQ_RELAXED) >= GQ_WAKE)) {
		INT32 z = 0;
		if (gq_running[k].compare_exchange_strong(z, 1)) {
			if (gq_started[k]) gq_thread[k].notify_wait();	// the last job is on its way out
			gq_started[k] = 1;
			gq_thread[k].notify();
		}
	}
}

// make the queued commands visible to the drawing threads, and wake them if idle
// force: wake idle drawing threads however little there is to do
static void gq_publish(INT32 force = 1)
{
	if (gq_w1_stale) {
		// (only set while the drawing threads are idle)
		if (gq_workers > 1) memcpy(&psxgpu_w1::gpu, &psxgpu_w0::gpu, sizeof(psxgpu_w0::gpu));
		gq_w1_stale = 0;
	}
	gq_head.store(gq_safe);
	for (INT32 k = 0; k < gq_workers; k++) gq_wake(k, force);
	gq_done();
}

// until every drawing thread has done 'need' words (all published)
static void gq_wait_done(UINT32 need)
{
	// usually done or nearly: look for a while, then sleep until the jobs end
	for (INT32 i = 0; ; i++) {
		INT32 left = 0;
		for (INT32 k = 0; k < gq_workers; k++) left |= gq_later(need, gq_tail[k].load(GQ_ACQUIRE));
		if (!left) break;
		if (i < 4096) { gq_relax(); continue; }
		if (need != gq_wr) {
			// part of the queue: the jobs won't end before the rest, keep looking
			gq_yield();
			continue;
		}
		for (INT32 k = 0; k < gq_workers; k++) {
			if (gq_started[k]) {
				gq_thread[k].notify_wait();		// a job only ends with the queue empty
				gq_started[k] = 0;
			}
		}
		for (INT32 k = 0; k < gq_workers; k++)
			if (gq_tail[k].load() != gq_wr) gq_wake(k, 1);
	}
}

// finish everything queued: afterwards the drawing state and VRAM are ours
static void gpu_sync()
{
	if (!gpu_threaded) return;
	gq_safe = gq_wr;	// (only called between commands)
	gq_publish();
	gq_wait_done(gq_wr);

	gq_writes.n = 0;
	gq_reads.n = 0;
	gq_done();
}

// the engines' VRAM to CPU state from the copy being read out, and back
// (save states, switching threads on / off; the drawing threads are idle)
static void gr_commit()
{
	if (gr_active) {
		gpu.xfer_mode = 2;
		gpu.xfer_cx = gr_pos % gr_w;
		gpu.xfer_cy = gr_pos / gr_w;
	} else if (gpu.xfer_mode == 2) {
		gpu.xfer_mode = 0;
	}
	gq_w1_stale = 1;
}

static void gr_resume()
{
	gr_active = 0;
	if (gpu_threaded && gpu.xfer_mode == 2)
		gr_start(gpu.xfer_x, gpu.xfer_y, gpu.xfer_w, gpu.xfer_h, gpu.xfer_cy * gpu.xfer_w + gpu.xfer_cx);
}

// two drawing threads: tell them where they must wait for each other
static void gq_post_event(UINT32 pos, UINT32 need, UINT32 end, INT32 excl)
{
	const UINT32 eh = gq_ev_head.load(GQ_RELAXED);
	for (;;) {
		UINT32 d0 = gq_ev_done[0].load(GQ_ACQUIRE), d1 = gq_ev_done[1].load(GQ_ACQUIRE);
		if (gq_later(d0, d1)) d0 = d1;
		if (eh - d0 < GQ_EVENTS) break;
		gq_publish();
		gq_yield();
	}
	gq_event *e = &gq_ev[eh & (GQ_EVENTS - 1)];
	e->pos = pos; e->need = need; e->end = end; e->excl = excl;
	gq_ev_head.store(eh + 1, GQ_RELEASE);
}

// the texels a textured primitive reads (u / v ranges, inclusive) and its CLUT
static INT32 gq_texture_rects(UINT32 tpage, UINT32 clut, INT32 u0, INT32 u1, INT32 v0, INT32 v1, gq_area *r)
{
	const INT32 tx = (tpage & 0x0f) << 6, ty = (((tpage & 0x10) << 4) | ((tpage & 0x800) >> 2)) & vram_ymask;
	const INT32 tp = (tpage >> 7) & 3;
	const INT32 shift = (tp == 0) ? 2 : (tp == 1) ? 1 : 0;

	// texture windows and wrapping can reach anywhere
	if (gm.texwin || u0 < 0 || u1 > 255) { u0 = 0; u1 = 255; }
	if (gm.texwin || v0 < 0 || v1 > 255) { v0 = 0; v1 = 255; }
	gq_rect(tx + (u0 >> shift), ty + v0, (u1 >> shift) - (u0 >> shift) + 1, v1 - v0 + 1, &r[0]);

	if (tp >= 2) return 1;
	gq_rect(((clut >> 16) & 0x3f) << 4, (clut >> 22) & vram_ymask, tp ? 256 : 16, 1, &r[1]);
	return 2;
}

// u / v range of a textured polygon's vertices (the interpolated values stay
// within it: the gradients' error is far below the 0.5 rounding)
static void gq_poly_uv(UINT32 c, INT32 *u0, INT32 *u1, INT32 *v0, INT32 *v1)
{
	const INT32 nv = (c & 8) ? 4 : 3, gouraud = (c >> 4) & 1;
	INT32 idx = 1;
	*u0 = *v0 = 255; *u1 = *v1 = 0;
	for (INT32 i = 0; i < nv; i++) {
		if (gouraud && i) idx++;	// colour
		idx++;						// x, y
		const UINT32 t = gm.cmd[idx++];
		const INT32 u = t & 0xff, v = (t >> 8) & 0xff;
		if (u < *u0) *u0 = u;
		if (u > *u1) *u1 = u;
		if (v < *v0) *v0 = v;
		if (v > *v1) *v1 = v;
	}
}

// a command starting at pos that reads nr rects and writes nw rects (end: just past it)
static void gq_hazards(UINT32 pos, UINT32 end, const gq_area *rd, INT32 nr, const gq_area *wr, INT32 nw, INT32 excl)
{
	UINT32 need = gq_done_seen;
	for (INT32 i = 0; i < nr; i++) need = gq_last_touching(&gq_writes, &rd[i], need);	// read after write
	for (INT32 i = 0; i < nw; i++) need = gq_last_touching(&gq_reads, &wr[i], need);	// write after read
	for (INT32 i = 0; i < nr && !excl; i++)
		for (INT32 j = 0; j < nw; j++)
			if (gq_overlap(&rd[i], &wr[j])) excl = 1;

	if (excl || (gq_later(need, gq_done_seen) && gq_later(need, gq_done()))) gq_post_event(pos, need, end, excl);

	for (INT32 i = 0; i < nr; i++) gq_add(&gq_reads, &rd[i], end);
}

// a whole command went into the queue: the parts that can't wait
static void gq_command_done()
{
	const UINT32 c = gm.cmd[0] >> 24;
	const UINT32 start = gq_wr - gm.cmd_need;
	gq_area rd[2], wr;
	INT32 nr = 0;

	if (c >= 0x20 && c < 0x40) {
		gq_draw_rect(&wr);
		if (c & 4) {	// textured: the second texcoord word carries the texture page
			UINT32 raw = gm.cmd[(c & 0x10) ? 5 : 4] >> 16;
			UINT32 tpage = gpu_fix_tpage(raw);
			gpu.status = gpu_status_tpage(gpu.status, raw, tpage, 0);
			gm.tpage = tpage;
			INT32 u0, u1, v0, v1;
			gq_poly_uv(c, &u0, &u1, &v0, &v1);
			nr = gq_texture_rects(tpage, gm.cmd[2], u0, u1, v0, v1, rd);
		}
		if (gq_workers > 1) gq_hazards(start, gq_wr, rd, nr, &wr, 1, 0);
		gq_add(&gq_writes, &wr, gq_wr);
	}
	else if (c >= 0x40 && c < 0x60) {	// lines (polylines: see PsxGpuWriteGP0)
		gq_draw_rect(&wr);
		if (gq_workers > 1) gq_hazards(start, gq_wr, rd, 0, &wr, 1, 0);
		gq_add(&gq_writes, &wr, gq_wr);
	}
	else if (c >= 0x60 && c < 0x80) {	// rectangles
		gq_draw_rect(&wr);
		if (c & 4) {
			INT32 size = (c >> 3) & 3;
			INT32 w = (size == 0) ? (gm.cmd[3] & 0x3ff) : (size == 1) ? 1 : (size == 2) ? 8 : 16;
			INT32 h = (size == 0) ? ((gm.cmd[3] >> 16) & 0x1ff) : w;
			INT32 u = gm.cmd[2] & 0xff, v = (gm.cmd[2] >> 8) & 0xff;
			if (w < 1) w = 1;
			if (h < 1) h = 1;
			INT32 u0 = (gm.flip & 1) ? u - w + 1 : u, v0 = (gm.flip & 2) ? v - h + 1 : v;	// (E1 flips)
			nr = gq_texture_rects(gm.tpage, gm.cmd[2], u0, u0 + w - 1, v0, v0 + h - 1, rd);
		}
		if (gq_workers > 1) gq_hazards(start, gq_wr, rd, nr, &wr, 1, 0);
		gq_add(&gq_writes, &wr, gq_wr);
	}
	else if (c == 0x02) {				// fill
		INT32 x = gm.cmd[1] & 0x3f0, y = (gm.cmd[1] >> 16) & vram_ymask;
		INT32 w = ((gm.cmd[2] & 0x3ff) + 15) & ~15, h = (gm.cmd[2] >> 16) & vram_ymask;
		if (w > 0 && h > 0) {
			gq_rect(x, y, w, h, &wr);
			if (gq_workers > 1) gq_hazards(start, gq_wr, rd, 0, &wr, 1, 0);
			gq_add(&gq_writes, &wr, gq_wr);
		}
	}
	else if (c >= 0x80 && c < 0xa0) {	// VRAM to VRAM (onto itself without setting mask bits: nothing, see cmd_copy)
		INT32 sx = gm.cmd[1] & 0x3ff, sy = (gm.cmd[1] >> 16) & vram_ymask;
		INT32 x = gm.cmd[2] & 0x3ff, y = (gm.cmd[2] >> 16) & vram_ymask;
		INT32 w = ((gm.cmd[3] - 1) & 0x3ff) + 1, h = (((gm.cmd[3] >> 16) - 1) & vram_ymask) + 1;
		INT32 same = !((gm.cmd[1] ^ gm.cmd[2]) & ((vram_ymask << 16) | 0x3ff));
		if (gm.set_mask || !same) {
			gq_rect(sx, sy, w, h, &rd[0]);
			gq_rect(x, y, w, h, &wr);
			// onto itself (setting mask bits) only reads the pixel it writes
			if (gq_workers > 1) gq_hazards(start, gq_wr, rd, same ? 0 : 1, &wr, 1, 0);
			gq_add(&gq_writes, &wr, gq_wr);
		}
	}
	else if (c >= 0xa0 && c < 0xc0) {	// CPU to VRAM: count the data words
		INT32 w = ((gm.cmd[2] - 1) & 0x3ff) + 1;
		INT32 h = (((gm.cmd[2] >> 16) - 1) & vram_ymask) + 1;
		gm.xfer_words = (w * h + 1) >> 1;
		gq_rect(gm.cmd[1] & 0x3ff, (gm.cmd[1] >> 16) & vram_ymask, w, h, &wr);
		if (gq_workers > 1) gq_hazards(start, gq_wr + gm.xfer_words, rd, 0, &wr, 1, 0);
		gq_add(&gq_writes, &wr, gq_wr + gm.xfer_words);
	}
	else if (c >= 0xc0 && c < 0xe0) {	// VRAM to CPU: the CPU reads it next
		INT32 x = gm.cmd[1] & 0x3ff, y = (gm.cmd[1] >> 16) & vram_ymask;
		INT32 w = ((gm.cmd[2] - 1) & 0x3ff) + 1, h = (((gm.cmd[2] >> 16) - 1) & vram_ymask) + 1;
		gq_area r;
		gq_rect(x, y, w, h, &r);
		gq_safe = gq_wr;
		gq_publish();
		gq_wait_done(gq_last_touching(&gq_writes, &r, gq_done()));
		gr_start(x, y, w, h, 0);
		gm.read_active = 1;
	}
	else if (c == 0x1f) {
		gpu.status |= 1 << 24;
		PsxSetIRQ(PSX_IRQ_GPU);
	}
	else if (c == 0xe1) {
		UINT32 tpage = gpu_fix_tpage(gm.cmd[0] & 0xffffff);
		gpu.status = gpu_status_tpage(gpu.status, gm.cmd[0] & 0xffffff, tpage, 1);
		gm.tpage = tpage;
		gm.flip = (tpage >> 12) & 3;
	}
	else if (c == 0xe2) {
		gm.texwin = gm.cmd[0] & 0xfffff;
	}
	else if (c == 0xe3) {
		gm.clip_x1 = gm.cmd[0] & 1023;
		gm.clip_y1 = gpu_area_y(gm.cmd[0]);
	}
	else if (c == 0xe4) {
		gm.clip_x2 = gm.cmd[0] & 1023;
		gm.clip_y2 = gpu_area_y(gm.cmd[0]);
	}
	else if (c == 0xe6) {
		gpu.status = (gpu.status & ~(3 << 11)) | ((gm.cmd[0] & 3) << 11);
		gm.set_mask = gm.cmd[0] & 1;
	}
}

void PsxGpuWriteGP0(UINT32 data)
{
	if (!gpu_threaded) { gp0_exec(data); return; }

	if (gq_wr - gq_done_seen >= GQ_SIZE - 1 && gq_wr - gq_done() >= GQ_SIZE - 1) {
		// queue full (a huge transfer): let the drawing threads catch up
		gq_publish();
		while (gq_wr - gq_done() >= GQ_SIZE - 1) gq_yield();
	}
	gq_ring[gq_wr++ & GQ_MASK] = data;

	if (gm.xfer_words) {
		gm.xfer_words--;
	} else if (gm.pl_active) {
		if ((data & 0xf000f000) == 0x50005000) gm.pl_active = 0;
		else gq_add_draw_area();
	} else {
		if (gm.cmd_len == 0) {
			UINT32 c = data >> 24;
			if (c >= 0x40 && c < 0x60 && (c & 0x08)) {
				gm.pl_active = 1;
				if (gq_workers > 1) {
					gq_area wr;
					gq_draw_rect(&wr);
					gq_hazards(gq_wr - 1, gq_wr, NULL, 0, &wr, 1, 0);
				}
				goto queued;
			}
			gm.cmd_need = command_length(c);
		}
		gm.cmd[gm.cmd_len++] = data;
		if (gm.cmd_len >= gm.cmd_need) {
			gm.cmd_len = 0;
			gq_command_done();
		}
	}

queued:
	// only whole commands are handed over (their waits are known by then)
	if (gm.cmd_len == 0) gq_safe = gq_wr;
	if (gq_safe - gq_head.load(GQ_RELAXED) >= GQ_PUBLISH) gq_publish(0);
}

// the queueing side's view after a save state load or a reset
static void gq_resync_parser()
{
	memcpy(gm.cmd, gpu.cmd, sizeof(gm.cmd));
	gm.cmd_len = gpu.cmd_len;
	gm.cmd_need = gpu.cmd_need;
	gm.pl_active = gpu.pl_active;
	gm.clip_x1 = gpu.clip_x1; gm.clip_y1 = gpu.clip_y1;
	gm.clip_x2 = gpu.clip_x2; gm.clip_y2 = gpu.clip_y2;
	gm.set_mask = gpu.set_mask;
	gm.read_active = (gpu.xfer_mode == 2);
	gm.tpage = gpu_tpage_from_status(gpu.status);
	gm.texwin = gpu.twmx | (gpu.twmy << 5) | (gpu.twox << 10) | (gpu.twoy << 15);
	gm.flip = gpu.ix | (gpu.iy << 1);
	gm.xfer_words = 0;
	if (gpu.xfer_mode == 1) {
		INT32 left = (gpu.xfer_h - gpu.xfer_cy) * gpu.xfer_w - gpu.xfer_cx;
		gm.xfer_words = (left + 1) >> 1;
	}
}

static void gq_set_rows()
{
	// two threads: the first draws the even rows, the second the odd ones
	psxgpu_w0::skip_rows = (gpu_threaded && gq_workers > 1) ? 2 : 0;
	psxgpu_w1::skip_rows = 1;
}

void PsxGpuSetThreaded(INT32 enable)
{
	gpu_sync();
	if (gpu_threaded) gr_commit();
	gpu_threaded = (enable && gq_ring && gq_thread[0].is_threaded()) ? 1 : 0;
	gq_set_rows();
	gq_resync_parser();
	gq_w1_stale = 1;
	gr_resume();
}

INT32 PsxGpuGetThreaded()
{
	return gpu_threaded;
}

// ---------------------------------------------------------------------------
// GP1

static INT32 lightgun_x = 0, lightgun_y = 0;	// see PsxGpuSetLightgun()

static void gpu_soft_reset()
{
	gpu.cmd_len = 0;
	gpu.pl_active = 0;
	gpu.xfer_mode = 0;
	gpu.status = 0x14802000;
	gpu.clip_x1 = 0; gpu.clip_y1 = 0;
	gpu.clip_x2 = 1023; gpu.clip_y2 = 1023;
	gpu.off_x = gpu.off_y = 0;
	gpu.disp_x = gpu.disp_y = 0;
	gpu.hstart = 0x260; gpu.hend = 0xc60;
	gpu.vstart = 0x010; gpu.vend = 0x100;
	gpu.twmx = gpu.twmy = gpu.twox = gpu.twoy = 0;
	gpu.set_mask = gpu.check_mask = 0;
	set_tpage(0, 1);
}

void PsxGpuWriteGP1(UINT32 data)
{
	// resets and info reads need the drawing side to have caught up; the
	// display registers (02 - 08) belong to this side and don't
	const UINT32 g1 = data >> 24;
	if (g1 == 0x01 && gpu_threaded && !gm.cmd_len && !gm.pl_active && !gm.xfer_words && !gm.read_active) {
		// between commands with no transfer going: the drawing side ends up
		// in exactly the state this resets to, so it needn't stop
		gpu.status &= ~(1 << 27);
		return;
	}
	if (g1 == 0x00 || g1 == 0x01 || g1 >= 0x09) gpu_sync();

	switch (g1)
	{
		case 0x00: gpu_soft_reset(); gq_resync_parser(); gq_w1_stale = 1; gr_active = 0; break;
		case 0x01:
			gpu.cmd_len = 0;
			gpu.pl_active = 0;
			gpu.xfer_mode = 0;
			gpu.status &= ~(1 << 27);
			gq_resync_parser();
			gq_w1_stale = 1;
			gr_active = 0;
		break;
		case 0x02: gpu.status &= ~(1 << 24); break;
		case 0x03: gpu.status = (gpu.status & ~(1 << 23)) | ((data & 1) << 23); break;
		case 0x04:
			gpu.status = (gpu.status & ~(3 << 29)) | ((data & 3) << 29);
			gpu.status &= ~(1 << 25);
			if ((data & 3) == 1 || (data & 3) == 2) gpu.status |= 1 << 25;
		break;
		case 0x05:
			gpu.disp_x = data & 1023;
			gpu.disp_y = gpu_area_y(data);
		break;
		case 0x06:
			gpu.hstart = data & 4095;
			gpu.hend = (data >> 12) & 4095;
		break;
		case 0x07:
			gpu.vstart = data & 1023;
			gpu.vend = (data >> 10) & 2047;
		break;
		case 0x08:
			gpu.status &= ~(127 << 16);
			gpu.status |= (data & 0x3f) << 17;
			gpu.status |= ((data & 0x40) >> 6) << 16;
		break;
		case 0x0d: lightgun_x = lightgun_y = 0; break;
		case 0x10:
			switch (data & 0xff) {
				case 0x02: gpu.info = gpu.twmx | (gpu.twmy << 5) | (gpu.twox << 10) | (gpu.twoy << 15); break;
				case 0x03: gpu.info = gpu.clip_x1 | (gpu.clip_y1 << ((gpu_type == 1) ? 12 : 10)); break;
				case 0x04: gpu.info = gpu.clip_x2 | (gpu.clip_y2 << ((gpu_type == 1) ? 12 : 10)); break;
				case 0x05: gpu.info = (gpu.off_x & 2047) | ((gpu.off_y & 2047) << ((gpu_type == 1) ? 12 : 11)); break;
				case 0x07: gpu.info = gpu_type; break;
				case 0x08: gpu.info = lightgun_x | (lightgun_y << 16); break;
				default: gpu.info = 0; break;
			}
		break;
	}
}

// ---------------------------------------------------------------------------
// reads / DMA

static UINT32 gpu_read_data();

UINT32 PsxGpuReadData()
{
	if (gpu_threaded) {
		if (!gr_active) return gpu.info;
		UINT32 lo = gr_buf[gr_pos++], hi = 0;
		if (gr_pos < gr_len) hi = gr_buf[gr_pos++];
		if (gr_pos >= gr_len) {
			gr_active = 0;
			gm.read_active = 0;
			gpu.status &= ~(1 << 27);
		}
		return lo | (hi << 16);
	}

	UINT32 d = gpu_read_data();
	gm.read_active = (gpu.xfer_mode == 2);
	gq_w1_stale = 1;
	return d;
}

static UINT32 gpu_read_data()
{
	gpu_sync();
	if (gpu.xfer_mode == 2) {
		UINT32 lo = transfer_read_pixel();
		UINT32 hi = (gpu.xfer_mode == 2) ? transfer_read_pixel() : 0;
		return lo | (hi << 16);
	}
	return gpu.info;
}

static INT32 gpu_in_vblank = 0;

void PsxGpuSetLightgun(INT32 x, INT32 y)
{
	lightgun_x = x;
	lightgun_y = y;
}

UINT32 PsxGpuReadStatus()
{
	UINT32 d = gpu.status;

	// bit 31 reads 0 during vblank (as in ares). sws99 polls it from its vblank
	// interrupt until it changes, which never ends if it only flips at vblank.
	if (!gpu_in_vblank &&
		(((gpu.status & (1 << 22)) && (gpu.status & (1 << 13))) ||
		(!(gpu.status & (1 << 22)) && (PsxGpuCurrentLine() & 1))))
		d |= 1U << 31;

	return d;
}

void PsxGpuDmaWrite(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask)
{
	while (words-- > 0) {
		PsxGpuWriteGP0(ram[(addr & ram_mask) >> 2]);
		addr += 4;
	}

	if (gpu_threaded && gq_safe != gq_head.load(GQ_RELAXED)) gq_publish();
}

void PsxGpuDmaRead(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask)
{
	while (words-- > 0) {
		ram[(addr & ram_mask) >> 2] = PsxGpuReadData();
		addr += 4;
	}
}

void PsxGpuVblankEnd()
{
	gpu_in_vblank = 0;
}

void PsxGpuVblank()
{
	gpu_in_vblank = 1;
	if (gpu.status & (1 << 22))
		gpu.status ^= 1 << 13;
	else
		gpu.status |= 1 << 13;
}

// ---------------------------------------------------------------------------
// display

static void display_size(INT32 *w, INT32 *h)
{
	switch ((gpu.status >> 17) & 3) {
		case 0: *w = (gpu.status & (1 << 16)) ? 368 : 256; break;
		case 1: *w = (gpu.status & (1 << 16)) ? 384 : 320; break;
		case 2: *w = 512; break;
		default: *w = 640; break;
	}

	if (gpu.status & (1 << 20))
		*h = (gpu.status & (1 << 19)) ? 512 : 256;
	else
		*h = (gpu.status & (1 << 19)) ? 480 : 240;
}

void PsxGpuGetDisplaySize(INT32 *pnWidth, INT32 *pnHeight)
{
	display_size(pnWidth, pnHeight);
}

INT32 PsxGpuDisplayEnabled()
{
	return (gpu.status & (1 << 23)) ? 0 : 1;
}

INT32 PsxGpuIsPal()
{
	return (gpu.status >> 20) & 1;
}

// visible area placement for the current display mode, shared by both outputs
struct disp_layout {
	INT32 top, lines, sy, left, cols, sx, rgb24, enabled;
};

static INT32 snap_left = 0;	// see PsxGpuSetSnapLeft()

void PsxGpuSetSnapLeft(INT32 enable)
{
	snap_left = enable;
}

static void display_layout(disp_layout *l, INT32 nWidth, INT32 nHeight)
{
	memset(l, 0, sizeof(*l));
	if (gpu.status & (1 << 23)) return; // display disabled

	INT32 scr_w, scr_h;
	display_size(&scr_w, &scr_h);
	if (scr_w > nWidth) scr_w = nWidth;
	if (scr_h > nHeight) scr_h = nHeight;

	INT32 pal = (gpu.status >> 20) & 1;
	INT32 overscan_top = pal ? 0x23 : 0x10;
	INT32 overscan_left = pal ? 0x27e : 0x260;

	INT32 top = gpu.vstart - overscan_top;
	INT32 lines = gpu.vend - gpu.vstart;
	INT32 sy = 0;

	if (top < 0) { sy = -top; lines += top; top = 0; }
	if (gpu.status & (1 << 22)) lines *= 2;
	if (lines > scr_h - top) lines = scr_h - top;

	INT32 offs = gpu.hstart - overscan_left;
	INT32 cols = ((gpu.hend - gpu.hstart) * scr_w) / 2560;
	INT32 sx = 0;

	// Many console games have a picture of the full width a few pixels to the
	// side, which a tv's borders hide (One Piece Grand Battle! 2's logos: 3, Rat
	// Attack: 11). It gave a black line on one side, and lost as much on the other.
	if (snap_left == 2 && cols == scr_w) {
		if (offs > 64) offs -= 64;
		else if (offs < -64) offs += 64;
		else offs = 0;
	}

	INT32 left = (snap_left == 1) ? 0 : (offs * scr_w) / 2560;

	if (left < 0) { sx = -left; cols += left; left = 0; }
	if (cols > scr_w - left) cols = scr_w - left;

	if (lines <= 0 || cols <= 0) return;

	l->top = top; l->lines = lines; l->sy = sy;
	l->left = left; l->cols = cols; l->sx = sx;
	l->rgb24 = (gpu.status >> 21) & 1;
	l->enabled = 1;
}

// one visible line as xBGR555 into dst[0 .. cols)
static void display_line(const disp_layout *l, INT32 y, UINT16 *dst)
{
	INT32 vy = gpu.disp_y + l->sy + y;
	INT32 cols = l->cols, sx = l->sx;

	if (!l->rgb24) {
		const UINT16 *src = &vram[(vy & vram_ymask) << 10];
		INT32 x0 = (gpu.disp_x + sx) & 1023;
		if (x0 + cols <= 1024) {
			src += x0;
			for (INT32 x = 0; x < cols; x++) dst[x] = src[x] & 0x7fff;
		} else {
			for (INT32 x = 0; x < cols; x++) dst[x] = src[(x0 + x) & 1023] & 0x7fff;
		}
	} else {
		// 24bpp: 3 bytes per pixel packed in the 16bit VRAM words
		UINT8 line[2048 * 2];
		INT32 base = gpu.disp_x;
		INT32 need = ((sx + cols) * 3 + 1) / 2 + 2;
		if (need > 2048) need = 2048;
		for (INT32 i = 0; i < need; i++) {
			UINT16 w = *VRAM(base + i, vy);
			line[i * 2 + 0] = w & 0xff;
			line[i * 2 + 1] = w >> 8;
		}
		INT32 x = 0;
		for (; x < cols; x++) {
			INT32 o = (sx + x) * 3;
			if (o + 2 >= need * 2) break;
			INT32 r = line[o + 0], g = line[o + 1], b = line[o + 2];
			dst[x] = (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10);
		}
		for (; x < cols; x++) dst[x] = 0;
	}
}

void PsxGpuDraw(UINT16 *pDest, INT32 nWidth, INT32 nHeight)
{
	gpu_sync();
	memset(pDest, 0, nWidth * nHeight * sizeof(UINT16));

	disp_layout l;
	display_layout(&l, nWidth, nHeight);
	if (!l.enabled) return;

	for (INT32 y = 0; y < l.lines; y++)
		display_line(&l, y, pDest + (l.top + y) * nWidth + l.left);
}

// Straight to the frontend's frame buffer. ctab holds 3 x 32 entries: the
// output colour of each 5 bit red, green and blue level on its own (as from
// BurnHighCol), which are OR'd together; nBpp is 2, 3 or 4 bytes per pixel.
void PsxGpuDrawDirect(UINT8 *pDest, INT32 nPitch, INT32 nBpp, INT32 nWidth, INT32 nHeight, const UINT32 *ctab)
{
	disp_layout l;
	display_layout(&l, nWidth, nHeight);

	if (gpu_threaded) {
		// the drawing thread can keep going while we show a part of VRAM that
		// nothing still queued will write to (the usual double buffering)
		INT32 busy = 0;		// (with the display off no VRAM is read)
		if (l.enabled) {
			INT32 y0 = (gpu.disp_y + l.sy) & vram_ymask, y1 = y0 + l.lines - 1;
			INT32 x0 = l.rgb24 ? gpu.disp_x : ((gpu.disp_x + l.sx) & 1023);
			INT32 x1 = x0 + (l.rgb24 ? ((l.sx + l.cols) * 3 + 1) / 2 + 2 : l.cols) - 1;
			if (x1 > 1023) { x0 = 0; x1 = 1023; }
			if (y1 >= vram_lines) { y0 = 0; y1 = vram_lines - 1; }
			gq_publish();
			busy = gq_area_busy(x0, y0, x1, y1);
		}
		if (busy) gpu_sync();
	}

	// two lookups per pixel: red + green (10 bits) and blue (5 bits); ~4KB, rebuilt per frame
	static UINT32 conv_rg[1024], conv_b[32];
	for (INT32 i = 0; i < 1024; i++) conv_rg[i] = ctab[i & 0x1f] | ctab[32 + (i >> 5)];
	for (INT32 i = 0; i < 32; i++) conv_b[i] = ctab[64 + i];
	const UINT32 black = conv_rg[0] | conv_b[0];

#ifdef PSX_GPU_SIMD
	// the usual colour tables (xRGB8888 / RGB565 with the top bits repeated
	// below) are done with shifts, 8 pixels at a time
	INT32 simd = 0;
	if (nBpp == 4 || nBpp == 2) {
		simd = 1;
		for (INT32 i = 0; i < 32 && simd; i++) {
			UINT32 c8 = (i << 3) | (i >> 2);
			if (nBpp == 4) {
				if (ctab[i] != (c8 << 16) || ctab[32 + i] != (c8 << 8) || ctab[64 + i] != c8) simd = 0;
			} else {
				if (ctab[i] != ((c8 >> 3) << 11) || ctab[32 + i] != ((c8 >> 2) << 5) || ctab[64 + i] != (c8 >> 3)) simd = 0;
			}
		}
	}
#endif

	UINT16 line[1024];

	for (INT32 y = 0; y < nHeight; y++)
	{
		UINT8 *row = pDest + y * nPitch;
		INT32 vis = l.enabled && y >= l.top && y < l.top + l.lines;
		INT32 x0 = vis ? l.left : nWidth, x1 = vis ? l.left + l.cols : nWidth;

		// the visible part of the line in xBGR555: straight from VRAM when it doesn't wrap
		const UINT16 *src = line;
		if (vis) {
			INT32 vy = gpu.disp_y + l.sy + (y - l.top);
			INT32 vx = (gpu.disp_x + l.sx) & 1023;
			if (!l.rgb24 && vx + l.cols <= 1024) src = &vram[((vy & vram_ymask) << 10) + vx];
			else display_line(&l, y - l.top, line);
		}

		switch (nBpp) {
			case 4: {
				UINT32 *d = (UINT32 *)row;
				for (INT32 x = 0; x < x0; x++) d[x] = black;
				UINT32 *dv = d + x0;
				INT32 x = 0;
#ifdef PSX_GPU_SIMD
				if (simd) {
					const __m128i m5 = _mm_set1_epi16(0x1f);
					for (; x + 8 <= x1 - x0; x += 8) {
						__m128i v = _mm_loadu_si128((const __m128i *)(src + x));
						__m128i r = _mm_and_si128(v, m5);
						__m128i g = _mm_and_si128(_mm_srli_epi16(v, 5), m5);
						__m128i b = _mm_and_si128(_mm_srli_epi16(v, 10), m5);
						r = _mm_or_si128(_mm_slli_epi16(r, 3), _mm_srli_epi16(r, 2));
						g = _mm_or_si128(_mm_slli_epi16(g, 3), _mm_srli_epi16(g, 2));
						b = _mm_or_si128(_mm_slli_epi16(b, 3), _mm_srli_epi16(b, 2));
						__m128i gb = _mm_or_si128(_mm_slli_epi16(g, 8), b);		// 16 bit: g << 8 | b
						_mm_storeu_si128((__m128i *)(dv + x), _mm_unpacklo_epi16(gb, r));
						_mm_storeu_si128((__m128i *)(dv + x + 4), _mm_unpackhi_epi16(gb, r));
					}
				}
#endif
				for (; x < x1 - x0; x++) { UINT32 v = src[x]; dv[x] = conv_rg[v & 0x3ff] | conv_b[(v >> 10) & 0x1f]; }
				for (INT32 xr = x1; xr < nWidth; xr++) d[xr] = black;
			}
			break;
			case 2: {
				UINT16 *d = (UINT16 *)row;
				for (INT32 x = 0; x < x0; x++) d[x] = black;
				UINT16 *dv = d + x0;
				INT32 x = 0;
#ifdef PSX_GPU_SIMD
				if (simd) {
					const __m128i m5 = _mm_set1_epi16(0x1f);
					for (; x + 8 <= x1 - x0; x += 8) {
						__m128i v = _mm_loadu_si128((const __m128i *)(src + x));
						__m128i r = _mm_and_si128(v, m5);
						__m128i g = _mm_and_si128(_mm_srli_epi16(v, 5), m5);
						__m128i b = _mm_and_si128(_mm_srli_epi16(v, 10), m5);
						g = _mm_or_si128(_mm_slli_epi16(g, 1), _mm_srli_epi16(g, 4));	// 6 bit green: (g8 >> 2)
						__m128i o = _mm_or_si128(_mm_or_si128(_mm_slli_epi16(r, 11), _mm_slli_epi16(g, 5)), b);
						_mm_storeu_si128((__m128i *)(dv + x), o);
					}
				}
#endif
				for (; x < x1 - x0; x++) { UINT32 v = src[x]; dv[x] = conv_rg[v & 0x3ff] | conv_b[(v >> 10) & 0x1f]; }
				for (INT32 xr = x1; xr < nWidth; xr++) d[xr] = black;
			}
			break;
			default: {
				for (INT32 x = 0; x < nWidth; x++) {
					UINT32 c = black;
					if (x >= x0 && x < x1) { UINT32 v = src[x - x0]; c = conv_rg[v & 0x3ff] | conv_b[(v >> 10) & 0x1f]; }
					row[x * 3 + 0] = c; row[x * 3 + 1] = c >> 8; row[x * 3 + 2] = c >> 16;
				}
			}
			break;
		}
	}
}

// ---------------------------------------------------------------------------
// init / state

void PsxGpuInit(INT32 lines)
{
	snap_left = 0;
	if (!psxgpu_w0::shade_ready) psxgpu_w0::build_shade_tables();
	if (!psxgpu_w1::shade_ready) psxgpu_w1::build_shade_tables();
#ifdef PSX_GPU_SIMD
	psxgpu_w0::simd_init();
	psxgpu_w1::simd_init();
#endif
	vram_lines = lines;
	vram_ymask = lines - 1;
	vram = (UINT16 *)BurnMalloc(1024 * lines * sizeof(UINT16));

	gq_ring = (UINT32 *)BurnMalloc(GQ_SIZE * sizeof(UINT32));
	gr_buf = (UINT16 *)BurnMalloc(1024 * lines * sizeof(UINT16));
	gr_active = 0;
	gq_head.store(0);
	gq_ev_head.store(0);
	for (INT32 k = 0; k < 2; k++) {
		gq_tail[k].store(0);
		gq_running[k].store(0);
		gq_ev_done[k].store(0);
		gq_started[k] = 0;
	}
	memset(gq_wk, 0, sizeof(gq_wk));
	gq_wr = gq_safe = gq_done_seen = 0;
	gq_writes.n = gq_reads.n = 0;

	// a second drawing thread when there are cores for it besides the CPUs' and
	// the first drawing thread's (not with two hyperthreaded cores)
	gq_workers = 1;
	gq_thread[0].init(gq_job<0>);
	if (thready_cpu_count() >= 4) {
		gq_thread[1].init(gq_job<1>);
		if (gq_thread[0].is_threaded() && gq_thread[1].is_threaded()) gq_workers = 2;
		else gq_thread[1].exit();
	}

	// (thready's fallback runs jobs straight away: drawing directly is then simpler)
	gpu_threaded = (gq_ring && gq_thread[0].is_threaded()) ? 1 : 0;
	gq_set_rows();
	gq_w1_stale = 1;
	memset(&gm, 0, sizeof(gm));
}

void PsxGpuExit()
{
	gpu_sync();
	gpu_threaded = 0;
	gq_thread[0].exit();
	gq_thread[1].exit();
	BurnFree(gq_ring);
	BurnFree(gr_buf);
	BurnFree(vram);
}

void PsxGpuReset()
{
	gpu_sync();
	memset(&gpu, 0, sizeof(gpu));
	gpu_in_vblank = 0;
	lightgun_x = lightgun_y = 0;
	memset(vram, 0, 1024 * vram_lines * sizeof(UINT16));
	gpu_soft_reset();
	gq_resync_parser();
	gq_w1_stale = 1;
	gr_active = 0;
}

void PsxGpuScan(INT32 nAction)
{
	gpu_sync();
	if (gpu_threaded) gr_commit();

	ScanVar(&gpu, sizeof(gpu), "PSX GPU");

	ScanVar(vram, 1024 * vram_lines * sizeof(UINT16), "PSX VRAM");

	SCAN_VAR(gpu_in_vblank);
	SCAN_VAR(lightgun_x);
	SCAN_VAR(lightgun_y);

	if (nAction & ACB_WRITE) {
		gq_resync_parser();
		gq_w1_stale = 1;
		gr_resume();
	}
}

