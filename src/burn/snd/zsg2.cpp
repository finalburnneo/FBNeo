// ZOOM ZSG-2 wavetable synthesizer
// Based on MAME dev by Olivier Galibert, R. Belmont, hap and superctr

#include "burnint.h"
#include "zsg2.h"
#include <math.h>
#include <stdint.h>

#define EMPHASIS_INITIAL_BIAS 0
// Adjusts the cutoff constant of the filter by right-shifting the filter state.
// The current value gives a -6dB cutoff frequency at about 81.5 Hz, assuming
// sample playback at 32.552 kHz.
#define EMPHASIS_FILTER_SHIFT (16-10)
#define EMPHASIS_ROUNDING 0x20
// Adjusts the output amplitude by right-shifting the filtered output. Should be
// kept relative to the filter shift. A too low value will cause clipping, while
// too high will cause quantization noise.
#define EMPHASIS_OUTPUT_SHIFT 1

#define STATUS_ACTIVE 0x8000

// 16 registers per channel, 48 channels
struct zchan
{
	uint16_t v[16];
	uint16_t status;
	uint32_t cur_pos;
	uint32_t step_ptr;
	uint32_t step;
	uint32_t start_pos;
	uint32_t end_pos;
	uint32_t loop_pos;
	uint32_t page;
	uint16_t vol;
	uint16_t vol_initial;
	uint16_t vol_target;
	int16_t vol_delta;
	uint16_t output_cutoff;
	uint16_t output_cutoff_initial;
	uint16_t output_cutoff_target;
	int16_t output_cutoff_delta;
	int32_t emphasis_filter_state;
	int32_t output_filter_state;
	uint8_t output_gain[4]; // Attenuation for output channels
	int16_t samples[5]; // +1 history
};

static uint16_t m_gain_tab[256];
static uint16_t m_reg[32];
static zchan m_chan[48];
static uint32_t m_sample_count;
static uint32_t *m_mem_base = NULL;		// the sample ROM, as 32 bit little endian words
static uint32_t m_read_address;
static uint32_t *m_mem_copy = NULL;		// cache of decoded blocks
static uint32_t m_mem_blocks;
static int16_t *m_full_samples = NULL;

static int16_t get_ramp(uint8_t val);
static inline uint16_t ramp(uint16_t current, uint16_t target, int16_t delta);
static void chan_w(int ch, int reg, uint16_t data);
static void control_w(int reg, uint16_t data);

static inline uint32_t read_memory(uint32_t offset)
{
	if (offset >= m_mem_blocks)
		return 0;

	return BURN_ENDIAN_SWAP_INT32(m_mem_base[offset]);
}

static int16_t *prepare_samples(uint32_t offset)
{
	uint32_t block = read_memory(offset);

	if (block == 0)
		return &m_full_samples[m_mem_blocks]; // overflow or 0

	if (block == m_mem_copy[offset])
		return &m_full_samples[offset * 4]; // cached

	m_mem_copy[offset] = block;
	offset *= 4;

	// decompress 32 bit block to 4 16-bit samples
	// 42222222 51111111 60000000 ssss3333
	m_full_samples[offset|0] = block >> 8 & 0x7f;
	m_full_samples[offset|1] = block >> 16 & 0x7f;
	m_full_samples[offset|2] = block >> 24 & 0x7f;
	m_full_samples[offset|3] = (block >> (8+1) & 0x40) | (block >> (16+2) & 0x20) | (block >> (24+3) & 0x10) | (block & 0xf);

	// sign-extend and shift
	uint8_t shift = block >> 4 & 0xf;
	for (uint32_t i = offset; i < (offset + 4); i++)
	{
		m_full_samples[i] <<= 9;
		m_full_samples[i] >>= shift;
	}

	return &m_full_samples[offset];
}

// Fill the buffer with filtered samples
static void filter_samples(zchan *ch)
{
	int16_t *raw_samples = prepare_samples(ch->page | ch->cur_pos);
	ch->samples[0] = ch->samples[4]; // we want to remember the last sample

	for (int i = 0; i < 4; i++)
	{
		ch->emphasis_filter_state += raw_samples[i]-((ch->emphasis_filter_state+EMPHASIS_ROUNDING)>>EMPHASIS_FILTER_SHIFT);

		int32_t sample = ch->emphasis_filter_state >> EMPHASIS_OUTPUT_SHIFT;
		ch->samples[i+1] = ((sample < -32768) ? -32768 : (sample > 32767) ? 32767 : sample);
	}
}

static void zsg2_render_one(INT32 *out)
{
	{
		int32_t mix[4] = {};

		// loop over all channels
		for (int ech = 0; ech < 48; ech++)
		{
			zchan &elem = m_chan[ech];
			if (~elem.status & STATUS_ACTIVE)
				continue;

			elem.step_ptr += elem.step;
			if (elem.step_ptr & 0xffff0000)
			{
				if (++elem.cur_pos >= elem.end_pos)
				{
					// loop sample
					elem.cur_pos = elem.loop_pos;
					if ((elem.cur_pos + 1) >= elem.end_pos)
					{
						// end of sample
						elem.vol = 0; //this should help the channel allocation just a bit
						elem.status &= ~STATUS_ACTIVE;
						continue;
					}
				}

				if (elem.cur_pos == elem.start_pos)
					elem.emphasis_filter_state = EMPHASIS_INITIAL_BIAS;

				elem.step_ptr &= 0xffff;
				filter_samples(&elem);
			}

			uint8_t sample_pos = elem.step_ptr >> 14 & 3;
			int32_t sample = elem.samples[sample_pos];

			// linear interpolation (hardware certainly does something similar)
			sample += (uint16_t(elem.step_ptr << 2 & 0xffff) * int16_t(elem.samples[sample_pos+1] - sample)) >> 16;

			// another filter...
			elem.output_filter_state += (sample - (elem.output_filter_state >> 16)) * elem.output_cutoff;
			sample = elem.output_filter_state >> 16;

			// To prevent DC bias, we need to slowly discharge the filter when the output filter cutoff is 0
			if (!elem.output_cutoff)
				elem.output_filter_state >>= 1;

			sample = (sample * elem.vol) >> 16;

			for (int output = 0; output < 4; output++)
			{
				int output_gain = elem.output_gain[output] & 0x1f; // left / right
				int32_t output_sample = sample;

				if (elem.output_gain[output] & 0x80) // perhaps ?
					output_sample = -output_sample;

				mix[output] += (output_sample * m_gain_tab[output_gain & 0x1f]) >> 16;
			}

			// Apply ramping every other update
			// It's possible key on is handled on the other sample
			if (m_sample_count & 1)
			{
				elem.vol = ramp(elem.vol, elem.vol_target, elem.vol_delta);
				elem.output_cutoff = ramp(elem.output_cutoff, elem.output_cutoff_target, elem.output_cutoff_delta);
			}
		}

		for (int output = 0; output < 4; output++)
			out[output] = (mix[output] < -32768) ? -32768 : (mix[output] > 32767) ? 32767 : mix[output];
	}
	m_sample_count++;
}

static void chan_w(int ch, int reg, uint16_t data)
{
	switch (reg)
	{
		case 0x0:
			// lo byte: unknown, 0 on most games
			// hi byte: start address low
			m_chan[ch].start_pos = (m_chan[ch].start_pos & 0xff00) | (data >> 8 & 0xff);
			break;

		case 0x1:
			// lo byte: start address high
			// hi byte: address page
			m_chan[ch].start_pos = (m_chan[ch].start_pos & 0x00ff) | (data << 8 & 0xff00);
			m_chan[ch].page = data << 8 & 0xff0000;
			break;

		case 0x2:
			// no function? always 0
			break;

		case 0x3:
			// unknown, always 0x0400. is this a flag?
			m_chan[ch].status &= 0x8000;
			m_chan[ch].status |= data & 0x7fff;
			break;

		case 0x4:
			// frequency
			m_chan[ch].step = data + 1;
			break;

		case 0x5:
			// lo byte: loop address low
			// hi byte: right output gain (direct)
			m_chan[ch].loop_pos = (m_chan[ch].loop_pos & 0xff00) | (data & 0xff);
			m_chan[ch].output_gain[3] = data >> 8;
			break;

		case 0x6:
			// end address
			m_chan[ch].end_pos = data;
			break;

		case 0x7:
			// lo byte: loop address high
			// hi byte: left output gain (direct)
			m_chan[ch].loop_pos = (m_chan[ch].loop_pos & 0x00ff) | (data << 8 & 0xff00);
			m_chan[ch].output_gain[2] = data >> 8;
			break;

		case 0x8:
			// IIR lowpass time constant (initial, latched on key on)
			m_chan[ch].output_cutoff_initial = data;
			break;

		case 0x9:
			// writes 0 at key on
			m_chan[ch].output_cutoff = data;
			break;

		case 0xa:
			// volume (initial, latched on key on)
			m_chan[ch].vol_initial = data;
			break;

		case 0xb:
			// writes 0 at key on
			m_chan[ch].vol = data;
			break;

		case 0xc:
			// IIR lowpass time constant (target)
			m_chan[ch].output_cutoff_target = data;
			break;

		case 0xd:
			// hi byte: DSP channel 1 (chorus) gain
			// lo byte: Filter ramping speed
			m_chan[ch].output_gain[1] = data >> 8;
			m_chan[ch].output_cutoff_delta = get_ramp(data & 0xff);
			break;

		case 0xe:
			// volume target
			m_chan[ch].vol_target = data;
			break;

		case 0xf:
			// hi byte: DSP channel 0 (reverb) gain
			// lo byte: Volume ramping speed
			m_chan[ch].output_gain[0] = data >> 8;
			m_chan[ch].vol_delta = get_ramp(data & 0xff);
			break;

		default:
			break;
	}

	m_chan[ch].v[reg] = data;
}

static uint16_t chan_r(int ch, int reg)
{
	switch (reg)
	{
		case 0x3:
			// no games read from this.
			return m_chan[ch].status;
		case 0x9:
			// pretty certain, though no games actually read from this.
			return m_chan[ch].output_cutoff;
		case 0xb:
			// lower 13 bits contain the output volume (used by G-NET driver to allocate voices)
			return m_chan[ch].vol >> 3;
		default:
			break;
	}

	return m_chan[ch].v[reg];
}

// Convert ramping register value to something more usable.
// Upper 4 bits is a shift amount, lower 4 bits is a 2's complement value.
// Get ramp amount by sign extending the low 4 bits, XOR by 8, then
// shifting it by the upper 4 bits.
// CPU uses a lookup table (stored in gdarius sound cpu ROM at 0x6332) to
// calculate this value, for now I'm generating an opproximate inverse.
static int16_t get_ramp(uint8_t val)
{
	int16_t frac = val << 12; // sign extend
	frac = ((frac >> 12) ^ 8) << (val >> 4);
	return (frac >> 4);
}

static inline uint16_t ramp(uint16_t current, uint16_t target, int16_t delta)
{
	int32_t rampval = current + delta;
	if (delta < 0 && rampval < target)
		rampval = target;
	else if (delta >= 0 && rampval > target)
		rampval = target;

	return rampval;
}

/******************************************************************************/

static void control_w(int reg, uint16_t data)
{
	switch (reg)
	{
		case 0x00: case 0x01: case 0x02:
		{
			// key on
			int base = (reg & 3) << 4;
			for (int i = 0; i < 16; i++)
			{
				if (data & (1 << i))
				{
					int ch = base | i;
					m_chan[ch].status |= STATUS_ACTIVE;
					m_chan[ch].cur_pos = m_chan[ch].start_pos - 1;
					m_chan[ch].step_ptr = 0x10000;
					// Ignoring the "initial volume" for now because it causes lots of clicking
					m_chan[ch].vol = 0; // m_chan[ch].vol_initial;
					m_chan[ch].vol_delta = 0x0400; // register 06 ?
					m_chan[ch].output_cutoff = m_chan[ch].output_cutoff_initial;
					m_chan[ch].output_filter_state = 0;
				}
			}
			break;
		}

		case 0x04: case 0x05: case 0x06:
		{
			// key off
			int base = (reg & 3) << 4;
			for (int i = 0; i < 16; i++)
			{
				if (data & (1 << i))
				{
					int ch = base | i;
					m_chan[ch].vol = 0;
					m_chan[ch].status &= ~STATUS_ACTIVE;
				}
			}
			break;
		}

//      case 0x0c: //These registers are sometimes written to by the CPU. Unknown purpose.
//          break;
//      case 0x0d:
//          break;
//      case 0x10:
//          break;

//      case 0x18:
//          break;

		case 0x1c:
			// rom readback address low (low 2 bits always 0)
			m_read_address = (m_read_address & 0x3fffc000) | (data >> 2 & 0x00003fff);
			break;
		case 0x1d:
			// rom readback address high
			m_read_address = (m_read_address & 0x00003fff) | (data << 14 & 0x3fffc000);
			break;

		default:
			if (reg < 0x20)
				m_reg[reg] = data;
			break;
	}
}

static uint16_t control_r(int reg)
{
	switch (reg)
	{
		case 0x14:
			// memory bus busy?
			// right before reading memory, it polls until low 8 bits are 0
			return 0;

		case 0x1e:
			// rom readback word low
			return read_memory(m_read_address) & 0xffff;
		case 0x1f:
			// rom readback word high
			return read_memory(m_read_address) >> 16;

		default:
			if (reg < 0x20)
				return m_reg[reg];
			break;
	}

	return 0;
}


void zsg2_init(UINT8 *rom, INT32 len)
{
	memset(m_chan, 0, sizeof(m_chan));
	memset(m_reg, 0, sizeof(m_reg));

	m_mem_base = (uint32_t*)rom;
	m_mem_blocks = len / 4;
	m_mem_copy = (uint32_t*)BurnMalloc(m_mem_blocks * sizeof(uint32_t));
	m_full_samples = (int16_t*)BurnMalloc((m_mem_blocks * 4 + 4) * sizeof(int16_t)); // +4 is for empty block
	memset(m_mem_copy, 0, m_mem_blocks * sizeof(uint32_t));
	memset(m_full_samples, 0, (m_mem_blocks * 4 + 4) * sizeof(int16_t));
	m_read_address = 0;

	// Generate the output gain table. Assuming -1dB per step for now.
	for (int i = 1; i < 32; i++)
	{
		double val = pow(10, -(31 - i) / 20.) * 65535.;
		m_gain_tab[i] = val;
	}
	m_gain_tab[0] = 0;
}

void zsg2_exit()
{
	BurnFree(m_mem_copy);
	BurnFree(m_full_samples);
	m_mem_base = NULL;
	m_mem_blocks = 0;
}

void zsg2_reset()
{
	m_read_address = 0;

	// stop playing and clear all channels
	control_w(4, 0xffff);
	control_w(5, 0xffff);
	control_w(6, 0xffff);

	for (int ch = 0; ch < 48; ch++)
		for (int reg = 0; reg < 0x10; reg++)
			chan_w(ch, reg, 0);
	m_sample_count = 0;
}

// one sample (32552Hz with the usual 25MHz clock) of the 4 outputs:
// 0 reverb send, 1 chorus send, 2 left, 3 right
void zsg2_sample(INT32 *out)
{
	zsg2_render_one(out);
}

void zsg2_write(INT32 offset, UINT16 data)
{
	if (offset < 0x300)
	{
		int chan = offset >> 4;
		int reg = offset & 0xf;

		chan_w(chan, reg, data);
	}
	else
	{
		control_w(offset - 0x300, data);
	}
}

UINT16 zsg2_read(INT32 offset)
{
	if (offset < 0x300)
	{
		int chan = offset >> 4;
		int reg = offset & 0xf;

		return chan_r(chan, reg);
	}
	else
	{
		return control_r(offset - 0x300);
	}
}

void zsg2_scan(INT32 nAction)
{
	if (nAction & ACB_DRIVER_DATA) {
		SCAN_VAR(m_reg);
		SCAN_VAR(m_chan);
		SCAN_VAR(m_sample_count);
		SCAN_VAR(m_read_address);

		if (nAction & ACB_WRITE) {
			// the decoded sample cache is rebuilt as it's used
			memset(m_mem_copy, 0, m_mem_blocks * sizeof(uint32_t));
		}
	}
}
