// burn_ymfm.cpp - shared FBNeo glue for the Aaron Giles' ymfm

#include "ymfm.h"
#include "burnint.h"
#include "timer.h"
#include "burn_ymfm.h"
extern "C" {
 #include "ay8910.h"
}

// core whose ssg stands in for the old interfaces' ay8910.c chips 0..n-1
static BurnYmfmCore *ssg_owner = NULL;

extern "C" void BurnYmfmAY8910SetPorts(INT32 chip, read8_handler portAread, read8_handler portBread, write8_handler portAwrite, write8_handler portBwrite)
{
	if (ssg_owner && ssg_owner->m_initted && chip >= 0 && chip < ssg_owner->m_num_chips) {
		BurnYmfmIntf *intf = ssg_owner->m_intf[chip];
		intf->m_port_r[0] = portAread;
		intf->m_port_r[1] = portBread;
		intf->m_port_w[0] = portAwrite;
		intf->m_port_w[1] = portBwrite;
		return;
	}

	AY8910SetPorts(chip, portAread, portBread, portAwrite, portBwrite);
}

void BurnYmfmCore::set_ssg_owner()
{
	ssg_owner = this;
}

// BurnYmfmIntf
BurnYmfmIntf::BurnYmfmIntf() :
	m_core(NULL), m_chipnum(0), m_timer_base(0), m_clock(1.0), m_irq_cb(NULL)
{
	for (INT32 i = 0; i < ymfm::ACCESS_CLASSES; i++) {
		m_mem[i] = NULL;
		m_mem_size[i] = 0;
		m_mem_writable[i] = 0;
	}
	m_port_r[0] = m_port_r[1] = NULL;
	m_port_w[0] = m_port_w[1] = NULL;
}

void BurnYmfmIntf::ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks)
{
	if (!m_core->m_uses_timer) return;
	if (BurnTimerCPUClockspeed == 0) return; // init/exit (no cpu attached yet / anymore)

	if (duration_in_clocks == 0) duration_in_clocks = 1;

	BurnOPMTimerCallback(m_timer_base + m_chipnum, tnum, (duration_in_clocks < 0) ? 0.0 : ((double)duration_in_clocks / m_clock));
}

void BurnYmfmIntf::ymfm_update_irq(bool asserted)
{
	if (m_irq_cb) m_irq_cb(m_chipnum, asserted ? 1 : 0);
}

uint8_t BurnYmfmIntf::ymfm_external_read(ymfm::access_class type, uint32_t address)
{
	if (type == ymfm::ACCESS_IO) {
		if (m_port_r[address & 1]) return m_port_r[address & 1](0);
		return 0xff;
	}

	if (m_mem[type] && address < m_mem_size[type]) {
		return m_mem[type][address];
	}

	return 0;
}

void BurnYmfmIntf::ymfm_external_write(ymfm::access_class type, uint32_t address, uint8_t data)
{
	if (type == ymfm::ACCESS_IO) {
		if (m_port_w[address & 1]) m_port_w[address & 1](0, data);
		return;
	}

	if (m_mem[type] && m_mem_writable[type] && address < m_mem_size[type]) {
		m_mem[type][address] = data;
	}
}

// BurnYmfmCore
BurnYmfmCore::BurnYmfmCore() :
	m_initted(0), m_num_chips(0), m_num_chans(0), m_num_routes(0), m_separate_volumes(NULL),
	m_uses_timer(0), m_add_signal(0), m_stream_cb(NULL), m_rate(1), m_decimate(1),
	m_fifo(NULL), m_fifo_size(0), m_fifo_rd(0), m_fifo_wr(0), m_frame_pos(0),
	m_step(0x10000), m_frac(0), m_out_pos(0)
{
	for (INT32 i = 0; i < BURN_YMFM_MAX_CHIPS; i++) {
		m_chip[i] = NULL;
		m_intf[i] = NULL;
	}
	memset(m_hist, 0, sizeof(m_hist));
}

void BurnYmfmCore::init_start(INT32 num_chips, INT32 num_chans, INT32 num_routes, INT32 (*stream_cb)(INT32), INT32 add_signal, INT32 uses_timer, INT32 (*timer_over_cb)(INT32, INT32), double (*get_time)())
{
	if (num_chips < 1) num_chips = 1;
	if (num_chips > BURN_YMFM_MAX_CHIPS) num_chips = BURN_YMFM_MAX_CHIPS;

	m_initted = 1;
	m_num_chips = num_chips;
	m_num_chans = num_chans;
	m_num_routes = num_routes;
	m_stream_cb = stream_cb;
	m_add_signal = add_signal;
	m_uses_timer = uses_timer;
	m_separate_volumes = NULL;

	INT32 timer_base = 0;
	if (m_uses_timer) {
		timer_base = BurnTimerInit(timer_over_cb, get_time, num_chips);
	}

	for (INT32 chip = 0; chip < BURN_YMFM_MAX_CHIPS; chip++) {
		m_chip[chip] = NULL;
		m_intf[chip] = new BurnYmfmIntf;
		m_intf[chip]->m_core = this;
		m_intf[chip]->m_chipnum = chip;
		m_intf[chip]->m_timer_base = timer_base;

		// default routes: route n = native output n, both speakers
		for (INT32 r = 0; r < BURN_YMFM_MAX_ROUTES; r++) {
			m_route_mask[chip][r] = (r < num_chans) ? (1 << r) : 0;
			m_volume[chip][r] = 1.00;
			m_route_dir[chip][r] = BURN_SND_ROUTE_BOTH;
			m_left_volume[chip][r] = 1.00;
			m_right_volume[chip][r] = 1.00;
			m_gain[chip][r] = 1.00;
		}
	}
}

void BurnYmfmCore::init_chip(INT32 chip, BurnYmfmChip *ymchip, INT32 clock)
{
	m_chip[chip] = ymchip;
	m_intf[chip]->m_clock = (double)clock;
}

void BurnYmfmCore::init_finish(INT32 clock)
{
	for (INT32 chip = 0; chip < m_num_chips; chip++) {
		m_chip[chip]->reset();
	}

	m_rate = m_chip[0]->sample_rate(clock);
	if (m_rate < 1) m_rate = 1;

	// box filter chips running way above the host rate (e.g. opn @ ssg fidelity)
	m_decimate = 1;
	if (nBurnSoundRate > 0) {
		m_decimate = m_rate / nBurnSoundRate;
		if (m_decimate < 1) m_decimate = 1;
	}

	if (nBurnSoundRate > 0) {
		m_step = (UINT32)(((double)m_rate / m_decimate) * 65536.0 / nBurnSoundRate);
	} else {
		m_step = 0x10000;
	}

	// a frame's worth at 10fps, plenty
	m_fifo_size = m_rate / 10 + 256;
	m_fifo = (INT32*)BurnMalloc(m_fifo_size * m_num_chips * m_num_chans * sizeof(INT32));
	memset(m_fifo, 0, m_fifo_size * m_num_chips * m_num_chans * sizeof(INT32));

	m_fifo_rd = m_fifo_wr = 0;
	m_frame_pos = 0;
	m_frac = 0;
	m_out_pos = 0;
	memset(m_hist, 0, sizeof(m_hist));
}

void BurnYmfmCore::exit()
{
	if (!m_initted) return;

	if (ssg_owner == this) ssg_owner = NULL;

	for (INT32 chip = 0; chip < BURN_YMFM_MAX_CHIPS; chip++) {
		delete m_chip[chip];
		m_chip[chip] = NULL;
		delete m_intf[chip];
		m_intf[chip] = NULL;
	}

	if (m_uses_timer) BurnTimerExit();

	BurnFree(m_fifo);
	m_fifo = NULL;
	std::vector<uint8_t>().swap(m_state);

	m_separate_volumes = NULL;
	m_add_signal = 0;
	m_stream_cb = NULL;
	m_initted = 0;
}

void BurnYmfmCore::reset()
{
	if (m_uses_timer) BurnTimerReset();

	for (INT32 chip = 0; chip < m_num_chips; chip++) {
		m_chip[chip]->reset();
	}
}

void BurnYmfmCore::set_route(INT32 chip, INT32 route, UINT32 chanmask, double volume, INT32 dir)
{
	if (chip < 0 || chip >= BURN_YMFM_MAX_CHIPS || route < 0 || route >= BURN_YMFM_MAX_ROUTES) return;

	m_route_mask[chip][route] = chanmask;
	m_volume[chip][route] = volume;
	m_route_dir[chip][route] = dir;
}

void BurnYmfmCore::set_gain(INT32 route, double gain)
{
	if (route < 0 || route >= BURN_YMFM_MAX_ROUTES) return;

	for (INT32 chip = 0; chip < BURN_YMFM_MAX_CHIPS; chip++) {
		m_gain[chip][route] = gain;
	}
}

// rendering
void BurnYmfmCore::generate_one(INT32 *row)
{
	for (INT32 chip = 0; chip < m_num_chips; chip++) {
		m_chip[chip]->generate(row + chip * m_num_chans);
	}
}

void BurnYmfmCore::mix_one(INT32 *row, INT32 &left, INT32 &right)
{
	double l = 0.0, r = 0.0;
	const INT32 separate = (m_separate_volumes) ? *m_separate_volumes : 0;

	for (INT32 chip = 0; chip < m_num_chips; chip++) {
		INT32 *chans = row + chip * m_num_chans;

		for (INT32 route = 0; route < m_num_routes; route++) {
			UINT32 mask = m_route_mask[chip][route];
			INT32 s = 0;
			for (INT32 c = 0; mask; c++, mask >>= 1) {
				if (mask & 1) s += chans[c];
			}

			const double g = s * m_gain[chip][route];

			if (separate) {
				l += g * m_left_volume[chip][route];
				r += g * m_right_volume[chip][route];
			} else {
				if (m_route_dir[chip][route] & BURN_SND_ROUTE_LEFT)  l += g * m_volume[chip][route];
				if (m_route_dir[chip][route] & BURN_SND_ROUTE_RIGHT) r += g * m_volume[chip][route];
			}
		}
	}

	left = (INT32)l;
	right = (INT32)r;
}

void BurnYmfmCore::render(INT32 position)
{
	if (!m_initted || !pBurnSoundOut) return;

	INT32 samples = position - m_frame_pos;
	if (samples <= 0) return;

	const INT32 rowsize = m_num_chips * m_num_chans;

	// make room
	if (m_fifo_wr + samples > m_fifo_size && m_fifo_rd > 0) {
		INT32 count = m_fifo_wr - m_fifo_rd;
		memmove(m_fifo, m_fifo + m_fifo_rd * rowsize, count * rowsize * sizeof(INT32));
		m_fifo_rd = 0;
		m_fifo_wr = count;
	}
	if (m_fifo_wr + samples > m_fifo_size) {
		samples = m_fifo_size - m_fifo_wr;
	}

	for (INT32 i = 0; i < samples; i++) {
		generate_one(m_fifo + (m_fifo_wr + i) * rowsize);
	}

	m_fifo_wr += samples;
	m_frame_pos = position;
}

void BurnYmfmCore::sync()
{
	if (m_stream_cb) render(m_stream_cb(m_rate));
}

void BurnYmfmCore::next_native(INT32 &left, INT32 &right)
{
	const INT32 rowsize = m_num_chips * m_num_chans;
	INT32 row[BURN_YMFM_MAX_CHIPS * BURN_YMFM_MAX_CHANS];
	INT32 l = 0, r = 0;

	for (INT32 d = 0; d < m_decimate; d++) {
		INT32 *src;

		if (m_fifo_rd < m_fifo_wr) {
			src = m_fifo + m_fifo_rd * rowsize;
			m_fifo_rd++;
		} else {
			generate_one(row);
			src = row;
			if (m_stream_cb) m_frame_pos++; // frame based (streamed) use only
		}

		INT32 ml, mr;
		mix_one(src, ml, mr);
		l += ml;
		r += mr;
	}

	left = l / m_decimate;
	right = r / m_decimate;
}

void BurnYmfmCore::pull(INT16 *dest, INT32 samples, INT32 add)
{
	for (INT32 i = 0; i < samples; i++) {
		m_frac += m_step;

		while (m_frac >= 0x10000) {
			INT32 l, r;
			next_native(l, r);

			m_hist[0][0] = m_hist[0][1]; m_hist[0][1] = m_hist[0][2]; m_hist[0][2] = m_hist[0][3]; m_hist[0][3] = l;
			m_hist[1][0] = m_hist[1][1]; m_hist[1][1] = m_hist[1][2]; m_hist[1][2] = m_hist[1][3]; m_hist[1][3] = r;

			m_frac -= 0x10000;
		}

		INT32 fp = (m_frac >> 4) & 0x0fff;
		INT32 l = INTERPOLATE4PS_16BIT(fp, m_hist[0][0], m_hist[0][1], m_hist[0][2], m_hist[0][3]);
		INT32 r = INTERPOLATE4PS_16BIT(fp, m_hist[1][0], m_hist[1][1], m_hist[1][2], m_hist[1][3]);

		if (add) {
			dest[i * 2 + 0] = BURN_SND_CLIP(dest[i * 2 + 0] + l);
			dest[i * 2 + 1] = BURN_SND_CLIP(dest[i * 2 + 1] + r);
		} else {
			dest[i * 2 + 0] = BURN_SND_CLIP(l);
			dest[i * 2 + 1] = BURN_SND_CLIP(r);
		}
	}
}

void BurnYmfmCore::update(INT16 *dest, INT32 segment_end)
{
	if (!m_initted) return;

	if (segment_end > nBurnSoundLen) segment_end = nBurnSoundLen;

	if (segment_end > m_out_pos) {
		if (nBurnSoundRate && dest) {
			pull(dest + m_out_pos * 2, segment_end - m_out_pos, m_add_signal);
		}
		m_out_pos = segment_end;
	}

	if (segment_end >= nBurnSoundLen) {
		// end of frame: what's left in the fifo starts the next frame
		const INT32 rowsize = m_num_chips * m_num_chans;
		INT32 count = m_fifo_wr - m_fifo_rd;
		if (count > 0 && m_fifo_rd > 0) {
			memmove(m_fifo, m_fifo + m_fifo_rd * rowsize, count * rowsize * sizeof(INT32));
		}
		if (count < 0) count = 0;
		m_fifo_rd = 0;
		m_fifo_wr = count;
		m_frame_pos = count;
		m_out_pos = 0;
	}
}

// timers
INT32 BurnYmfmCore::timer_over(INT32 chip, INT32 tnum)
{
	if (!m_initted || chip < 0 || chip >= m_num_chips || m_intf[chip] == NULL) return 0;

	sync(); // timer A can key-on (CSM), get the stream up to now first

	m_intf[chip]->timer_expired(tnum);

	return 0;
}

// savestates
#define BURN_YMFM_SCAN_FIFO		64

void BurnYmfmCore::scan(INT32 nAction, INT32 *pnMin)
{
	if (!m_initted) return;

	if (m_uses_timer) BurnTimerScan(nAction, pnMin);

	if ((nAction & ACB_DRIVER_DATA) == 0) return;

	for (INT32 chip = 0; chip < m_num_chips; chip++) {
		// ymfm's own save-state, serialized into a buffer of constant size
		{
			ymfm::ymfm_saved_state state(m_state, true);
			m_chip[chip]->save_restore(state);
		}

		ScanVar(&m_state[0], m_state.size(), "ymfm chip");

		if (nAction & ACB_WRITE) {
			ymfm::ymfm_saved_state state(m_state, false);
			m_chip[chip]->save_restore(state);
			m_chip[chip]->invalidate_caches();
		}
	}

	// resampler & fifo, needed for deterministic state loads (rollback, runahead)
	const INT32 rowsize = m_num_chips * m_num_chans;

	INT32 count = m_fifo_wr - m_fifo_rd;
	if (count < 0) count = 0;
	if (count > BURN_YMFM_SCAN_FIFO) count = BURN_YMFM_SCAN_FIFO;

	if (m_fifo_rd > 0) {
		memmove(m_fifo, m_fifo + m_fifo_rd * rowsize, (m_fifo_wr - m_fifo_rd) * rowsize * sizeof(INT32));
		m_fifo_wr -= m_fifo_rd;
		m_fifo_rd = 0;
	}
	memset(m_fifo + count * rowsize, 0, (BURN_YMFM_SCAN_FIFO - count) * rowsize * sizeof(INT32));

	SCAN_VAR(count);
	SCAN_VAR(m_frame_pos);
	SCAN_VAR(m_frac);
	SCAN_VAR(m_out_pos);
	ScanVar(m_hist, sizeof(m_hist), "ymfm resampler");
	ScanVar(m_fifo, BURN_YMFM_SCAN_FIFO * rowsize * sizeof(INT32), "ymfm fifo");

	if (nAction & ACB_WRITE) {
		if (count < 0) count = 0;
		if (count > BURN_YMFM_SCAN_FIFO) count = BURN_YMFM_SCAN_FIFO;
		m_fifo_rd = 0;
		m_fifo_wr = count;
	}
}
