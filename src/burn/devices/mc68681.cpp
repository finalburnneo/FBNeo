// MC68681 / SCN2681 DUART
// Based on MAME's mc68681.cpp by Mariusz Wojcieszek, R. Belmont, Joseph Zatarski

#include "burnint.h"
#include "mc68681.h"
#include "stddef.h"

#define ISR_INPUT_CHANGE	0x80
#define ISR_COUNTER_READY	0x08

#define SR_OVERRUN			0x10
#define SR_TX_EMPTY			0x08
#define SR_TX_READY			0x04
#define SR_FIFO_FULL		0x02
#define SR_RX_READY			0x01

#define RX_FIFO_SIZE		3

struct mc68681_channel
{
	UINT8 mr[2];
	UINT8 mr_ptr;
	UINT8 csr;
	UINT8 rx_enabled;
	UINT8 tx_enabled;
	UINT8 errors;
	UINT8 fifo[RX_FIFO_SIZE];
	UINT8 fifo_num;
};

struct mc68681_chip
{
	mc68681_channel channel[2];

	UINT8 acr;
	UINT8 imr;
	UINT8 isr;			// only the bits which aren't derived from the channels
	UINT8 ivr;
	UINT8 opcr;
	UINT8 opr;
	UINT8 ipcr;
	UINT8 inputs;
	UINT8 irq_state;

	UINT16 preset;
	INT32 count;
	INT32 running;
	INT32 half_period;

	INT32 last_cycles;
	INT64 fraction;

	// not scanned past this point
	INT32 clock;
	INT32 host_clock;
	INT32 (*host_cycles)();
	void (*irq)(INT32);
	void (*tx)(INT32, UINT8);
	void (*out)(UINT8);
};

static mc68681_chip chips[MC68681_MAX];

static const INT32 baud_rates[2][16] = {
	{ 50, 110, 134, 200, 300, 600, 1200, 1050, 2400, 4800, 7200, 9600, 38400, 0, 0, 0 },
	{ 75, 110, 134, 150, 300, 600, 1200, 2000, 2400, 4800, 1800, 9600, 19200, 0, 0, 0 }
};

static UINT8 channel_status(mc68681_channel *ch)
{
	UINT8 ret = ch->errors;

	if (ch->fifo_num) ret |= SR_RX_READY;
	if (ch->fifo_num == RX_FIFO_SIZE) ret |= SR_FIFO_FULL;
	if (ch->tx_enabled) ret |= SR_TX_READY | SR_TX_EMPTY;

	return ret;
}

static UINT8 interrupt_status(mc68681_chip *p)
{
	UINT8 ret = p->isr;

	for (INT32 i = 0; i < 2; i++) {
		mc68681_channel *ch = &p->channel[i];
		UINT8 sr = channel_status(ch);

		if (sr & SR_TX_READY) ret |= 0x01 << (i * 4);
		if (sr & ((ch->mr[0] & 0x40) ? SR_FIFO_FULL : SR_RX_READY)) ret |= 0x02 << (i * 4);
	}

	return ret;
}

static void update_irq(mc68681_chip *p)
{
	UINT8 state = (interrupt_status(p) & p->imr) ? 1 : 0;

	if (state != p->irq_state) {
		p->irq_state = state;
		if (p->irq) p->irq(state);
	}
}

static void update_outputs(mc68681_chip *p)
{
	if (p->out) p->out(p->opr ^ 0xff);
}

static INT32 counter_rate(mc68681_chip *p)
{
	INT32 set = p->acr >> 7;

	switch ((p->acr >> 4) & 7)
	{
		case 1: return baud_rates[set][p->channel[0].csr & 0x0f]; // TxCA
		case 2: return baud_rates[set][p->channel[1].csr & 0x0f]; // TxCB
		case 3:
		case 7: return p->clock / 16;
	}

	return p->clock; // IP2 isn't connected to anything here
}

static void start_counter(mc68681_chip *p)
{
	p->count = p->preset ? p->preset : 1;
	p->running = 1;
	p->fraction = 0;
}

static void counter_expired(mc68681_chip *p)
{
	if (p->acr & 0x40)
	{
		// timer: a square wave, ready on every second underflow
		p->half_period ^= 1;

		if ((p->opcr & 0x0c) == 0x04) {
			p->opr ^= 0x08;
			update_outputs(p);
		}

		if (p->half_period == 0) p->isr |= ISR_COUNTER_READY;

		p->count += p->preset ? p->preset : 1;
	}
	else
	{
		// counter: keeps counting down from 0xffff
		if ((p->opcr & 0x0c) == 0x04) {
			p->opr |= 0x08;
			update_outputs(p);
		}

		p->isr |= ISR_COUNTER_READY;
		p->count += 0xffff;
	}
}

void mc68681_update(INT32 num)
{
	mc68681_chip *p = &chips[num];

	INT32 cycles = p->host_cycles() - p->last_cycles;
	if (cycles <= 0) return;
	p->last_cycles += cycles;

	if (p->running == 0) return;

	p->fraction += (INT64)cycles * counter_rate(p);
	INT64 ticks = p->fraction / p->host_clock;
	p->fraction -= ticks * p->host_clock;
	p->count -= (INT32)ticks;

	while (p->count <= 0) counter_expired(p);

	update_irq(p);
}

void mc68681_new_frame(INT32 num, INT32 nCycles)
{
	mc68681_update(num);
	chips[num].last_cycles -= nCycles;
}

void mc68681_receive(INT32 num, INT32 channel, UINT8 data)
{
	mc68681_chip *p = &chips[num];
	mc68681_channel *ch = &p->channel[channel];

	if (ch->rx_enabled == 0) return;

	if (ch->fifo_num == RX_FIFO_SIZE) {
		ch->errors |= SR_OVERRUN;
	} else {
		ch->fifo[ch->fifo_num++] = data;
	}

	update_irq(p);
}

void mc68681_set_input_port(INT32 num, UINT8 data)
{
	mc68681_chip *p = &chips[num];
	UINT8 changed = (p->inputs ^ data) & 0x0f;

	p->inputs = data;

	if (changed) {
		p->ipcr = (p->ipcr & 0xf0) | (changed << 4) | (data & 0x0f);
		if (changed & p->acr) p->isr |= ISR_INPUT_CHANGE;
		update_irq(p);
	}
}

static UINT8 channel_read(mc68681_chip *p, INT32 which, INT32 offset)
{
	mc68681_channel *ch = &p->channel[which];
	UINT8 ret = 0xff;

	switch (offset)
	{
		case 0:
			ret = ch->mr[ch->mr_ptr];
			ch->mr_ptr = 1;
		break;

		case 1:
			ret = channel_status(ch);
		break;

		case 3:
			ret = ch->fifo[0];
			if (ch->fifo_num) {
				for (INT32 i = 1; i < RX_FIFO_SIZE; i++) ch->fifo[i - 1] = ch->fifo[i];
				ch->fifo_num--;
			}
			update_irq(p);
		break;
	}

	return ret;
}

static void channel_write(mc68681_chip *p, INT32 num, INT32 which, INT32 offset, UINT8 data)
{
	mc68681_channel *ch = &p->channel[which];

	switch (offset)
	{
		case 0:
			ch->mr[ch->mr_ptr] = data;
			ch->mr_ptr = 1;
		break;

		case 1:
			ch->csr = data;
		break;

		case 2:
			switch ((data >> 4) & 7)
			{
				case 1: ch->mr_ptr = 0; break;
				case 2: ch->rx_enabled = 0; ch->fifo_num = 0; break;
				case 3: ch->tx_enabled = 0; break;
				case 4: ch->errors = 0; break;
			}
			if (data & 0x01) ch->rx_enabled = 1;
			if (data & 0x02) ch->rx_enabled = 0;
			if (data & 0x04) ch->tx_enabled = 1;
			if (data & 0x08) ch->tx_enabled = 0;
		break;

		case 3:
			if (ch->tx_enabled) {
				if ((ch->mr[1] & 0xc0) == 0x80) {
					mc68681_receive(num, which, data); // local loopback
				} else if (p->tx) {
					p->tx(which, data);
				}
			}
		break;
	}

	update_irq(p);
}

UINT8 mc68681_read(INT32 num, INT32 offset)
{
	mc68681_chip *p = &chips[num];
	UINT8 ret = 0xff;

	mc68681_update(num);

	switch (offset & 0x0f)
	{
		case 0x00:
		case 0x01:
		case 0x03:
			return channel_read(p, 0, offset & 3);

		case 0x04:
			ret = p->ipcr;
			p->ipcr &= 0x0f;
			p->isr &= ~ISR_INPUT_CHANGE;
			update_irq(p);
			return ret;

		case 0x05:
			return interrupt_status(p);

		case 0x06:
			return p->count >> 8;

		case 0x07:
			return p->count & 0xff;

		case 0x08:
		case 0x09:
		case 0x0b:
			return channel_read(p, 1, offset & 3);

		case 0x0c:
			return p->ivr;

		case 0x0d:
			return p->inputs | 0xc0;

		case 0x0e:
			if (p->acr & 0x40) p->half_period = 0;
			start_counter(p);
			return ret;

		case 0x0f:
			if (~p->acr & 0x40) {
				p->running = 0;
				if ((p->opcr & 0x0c) == 0x04) {
					p->opr &= ~0x08;
					update_outputs(p);
				}
			}
			p->isr &= ~ISR_COUNTER_READY;
			update_irq(p);
			return ret;
	}

	return ret;
}

void mc68681_write(INT32 num, INT32 offset, UINT8 data)
{
	mc68681_chip *p = &chips[num];

	mc68681_update(num);

	switch (offset & 0x0f)
	{
		case 0x00:
		case 0x01:
		case 0x02:
		case 0x03:
			channel_write(p, num, 0, offset & 3, data);
		return;

		case 0x04:
		{
			UINT8 old = p->acr;
			p->acr = data;

			if ((old ^ data) & 0x40) {
				if (data & 0x40) {
					p->half_period = 0;
					start_counter(p);
				} else {
					p->running = 0;
				}
			}

			if ((p->ipcr >> 4) & data) p->isr |= ISR_INPUT_CHANGE;
			update_irq(p);
		}
		return;

		case 0x05:
			p->imr = data;
			update_irq(p);
		return;

		case 0x06:
			p->preset = (p->preset & 0x00ff) | (data << 8);
		return;

		case 0x07:
			p->preset = (p->preset & 0xff00) | data;
		return;

		case 0x08:
		case 0x09:
		case 0x0a:
		case 0x0b:
			channel_write(p, num, 1, offset & 3, data);
		return;

		case 0x0c:
			p->ivr = data;
		return;

		case 0x0d:
			p->opcr = data;
		return;

		case 0x0e:
			p->opr |= data;
			update_outputs(p);
		return;

		case 0x0f:
			p->opr &= ~data;
			update_outputs(p);
		return;
	}
}

UINT8 mc68681_get_irq_vector(INT32 num)
{
	return chips[num].ivr;
}

void mc68681_reset(INT32 num)
{
	mc68681_chip *p = &chips[num];
	UINT8 inputs = p->inputs;

	memset(p, 0, STRUCT_SIZE_HELPER(mc68681_chip, fraction));

	p->inputs = inputs;
	p->ivr = 0x0f;

	if (p->irq) p->irq(0);
	update_outputs(p);
}

void mc68681_init(INT32 num, INT32 nClock, INT32 nHostClock, INT32 (*pHostTotalCycles)(), void (*irq)(INT32 state))
{
	mc68681_chip *p = &chips[num];

	memset(p, 0, sizeof(mc68681_chip));

	p->clock = nClock;
	p->host_clock = nHostClock;
	p->host_cycles = pHostTotalCycles;
	p->irq = irq;
}

void mc68681_set_tx_callback(INT32 num, void (*tx)(INT32 channel, UINT8 data))
{
	chips[num].tx = tx;
}

void mc68681_set_output_callback(INT32 num, void (*out)(UINT8 data))
{
	chips[num].out = out;
}

void mc68681_exit()
{
	memset(chips, 0, sizeof(chips));
}

void mc68681_scan(INT32 nAction, INT32 *pnMin)
{
	if (nAction & ACB_DRIVER_DATA) {
		for (INT32 i = 0; i < MC68681_MAX; i++) {
			ScanVar(&chips[i], STRUCT_SIZE_HELPER(mc68681_chip, fraction), "MC68681 DUART");
		}
	}
}
