// How the sound gets from the chip to pBurnSoundOut:
//  - the chips run at their native rate.  Register writes (and timer expiry)
//    first bring the chip up to "now" through the stream callback, those
//    samples are kept in a fifo.
//  - at the end of the frame the resampler pulls the fifo empty (generating
//    whatever is still missing), mixes the outputs through the routes, and
//    interpolates (4-point) to nBurnSoundRate.  For chips running at many
//    times the host rate (OPN, ssg fidelity) a box filter decimates first.
//  - whatever was rendered past the end of the frame stays in the fifo and is
//    counted as the start of the next frame (same as the old burn_ym* cores).

#ifndef BURN_YMFM_H
#define BURN_YMFM_H

#include "ymfm.h"
#include <vector>

#define BURN_YMFM_MAX_CHIPS		3
#define BURN_YMFM_MAX_CHANS		6
#define BURN_YMFM_MAX_ROUTES	4

class BurnYmfmCore;

// chip wrapper (lets the core treat every ymfm chip the same way)
class BurnYmfmChip
{
public:
	virtual ~BurnYmfmChip() { }
	virtual void reset() = 0;
	virtual void generate(INT32 *out) = 0;
	virtual void save_restore(ymfm::ymfm_saved_state &state) = 0;
	virtual void invalidate_caches() = 0;
	virtual UINT8 read(UINT32 offset) = 0;
	virtual void write(UINT32 offset, UINT8 data) = 0;
	virtual UINT32 sample_rate(UINT32 clock) = 0;
};

template<class ChipType>
class BurnYmfmChipT : public BurnYmfmChip
{
public:
	ChipType m_chip;

	BurnYmfmChipT(ymfm::ymfm_interface &intf) : m_chip(intf) { }

	virtual void reset() { m_chip.reset(); }
	virtual void generate(INT32 *out)
	{
		typename ChipType::output_data output;
		m_chip.generate(&output);
		for (UINT32 i = 0; i < ChipType::OUTPUTS; i++) out[i] = output.data[i];
	}
	virtual void save_restore(ymfm::ymfm_saved_state &state) { m_chip.save_restore(state); }
	virtual void invalidate_caches() { m_chip.invalidate_caches(); }
	virtual UINT8 read(UINT32 offset) { return m_chip.read(offset); }
	virtual void write(UINT32 offset, UINT8 data) { m_chip.write(offset, data); }
	virtual UINT32 sample_rate(UINT32 clock) { return m_chip.sample_rate(clock); }
};

// ymfm <-> FBNeo interface (one per chip)
class BurnYmfmIntf : public ymfm::ymfm_interface
{
public:
	BurnYmfmCore *m_core;
	INT32 m_chipnum;
	INT32 m_timer_base;
	double m_clock;

	void (*m_irq_cb)(INT32, INT32);		// FM_IRQHANDLER / OPL_IRQHANDLER style: (chip, state)

	// external memory (adpcm rom/ram, wavetable)
	UINT8 *m_mem[ymfm::ACCESS_CLASSES];
	UINT32 m_mem_size[ymfm::ACCESS_CLASSES];
	INT32 m_mem_writable[ymfm::ACCESS_CLASSES];

	// io ports (ssg ports a/b, y8950 i/o)
	UINT8 (*m_port_r[2])(UINT32);
	void (*m_port_w[2])(UINT32, UINT32);

	BurnYmfmIntf();

	virtual void ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks);
	virtual void ymfm_update_irq(bool asserted);
	virtual uint8_t ymfm_external_read(ymfm::access_class type, uint32_t address);
	virtual void ymfm_external_write(ymfm::access_class type, uint32_t address, uint8_t data);

	void timer_expired(INT32 tnum) { m_engine->engine_timer_expired(tnum); }
};

// the core: chips, timers, stream, fifo, resampler and mixer
class BurnYmfmCore
{
public:
	INT32 m_initted;
	INT32 m_num_chips;
	INT32 m_num_chans;						// native outputs per chip
	INT32 m_num_routes;						// routes per chip

	BurnYmfmChip *m_chip[BURN_YMFM_MAX_CHIPS];
	BurnYmfmIntf *m_intf[BURN_YMFM_MAX_CHIPS];

	// routes: each one mixes a set of native outputs (bitmask)
	UINT32 m_route_mask[BURN_YMFM_MAX_CHIPS][BURN_YMFM_MAX_ROUTES];
	double m_volume[BURN_YMFM_MAX_CHIPS][BURN_YMFM_MAX_ROUTES];
	INT32 m_route_dir[BURN_YMFM_MAX_CHIPS][BURN_YMFM_MAX_ROUTES];
	double m_left_volume[BURN_YMFM_MAX_CHIPS][BURN_YMFM_MAX_ROUTES];
	double m_right_volume[BURN_YMFM_MAX_CHIPS][BURN_YMFM_MAX_ROUTES];
	INT32 *m_separate_volumes;				// -> bYMxxxxUseSeperateVolumes (or NULL)
	double m_gain[BURN_YMFM_MAX_CHIPS][BURN_YMFM_MAX_ROUTES];	// level calibration vs. the old cores (not touched by SetRoute)

	INT32 m_uses_timer;
	INT32 m_add_signal;
	INT32 (*m_stream_cb)(INT32);

	INT32 m_rate;							// native rate
	INT32 m_decimate;						// box-filter decimation before the resampler

	// fifo of native samples, m_num_chips * m_num_chans per entry
	INT32 *m_fifo;
	INT32 m_fifo_size;
	INT32 m_fifo_rd;
	INT32 m_fifo_wr;
	INT32 m_frame_pos;						// native samples rendered in this frame (stream position)

	// resampler
	UINT32 m_step;							// 16.16
	UINT32 m_frac;
	INT32 m_hist[2][4];
	INT32 m_out_pos;						// next host sample (frame based updates)

	std::vector<uint8_t> m_state;

	BurnYmfmCore();

	// init: call init_chip() for each chip after this, then init_finish()
	void init_start(INT32 num_chips, INT32 num_chans, INT32 num_routes, INT32 (*stream_cb)(INT32), INT32 add_signal, INT32 uses_timer, INT32 (*timer_over)(INT32, INT32), double (*get_time)() = NULL);
	void set_ssg_owner();					// this core's ssg answers AY8910SetPorts() for chips 0..n-1
	void init_chip(INT32 chip, BurnYmfmChip *ymchip, INT32 clock);
	void init_finish(INT32 clock);
	void exit();
	void reset();

	void set_route(INT32 chip, INT32 route, UINT32 chanmask, double volume, INT32 dir);
	void set_gain(INT32 route, double gain);	// all chips

	// rendering
	void render(INT32 position);			// native samples, frame relative
	void sync();							// render up to the stream callback's position
	void pull(INT16 *dest, INT32 samples, INT32 add);
	void update(INT16 *dest, INT32 segment_end);	// frame based (dest = frame start)

	// timers
	INT32 timer_over(INT32 chip, INT32 tnum);

	void scan(INT32 nAction, INT32 *pnMin);

private:
	void generate_one(INT32 *row);
	void mix_one(INT32 *row, INT32 &left, INT32 &right);
	void next_native(INT32 &left, INT32 &right);
};

#endif
