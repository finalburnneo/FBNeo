// license:BSD-3-Clause
// copyright-holders:Peter Trauner, Mathis Rosenhauer
// MOS 6522 VIA (Versatile Interface Adapter)

#include "burnint.h"
#include "via6522.h"

#define CA1_LOW_TO_HIGH(c)		(c & 0x01)
#define CB1_LOW_TO_HIGH(c)		(c & 0x10)
#define CA2_INPUT(c)			(!(c & 0x08))
#define CA2_LOW_TO_HIGH(c)		((c & 0x0c) == 0x04)
#define CA2_HIGH_TO_LOW(c)		((c & 0x0c) == 0x00)
#define CA2_IND_IRQ(c)			((c & 0x0a) == 0x02)
#define CA2_AUTO_HS(c)			((c & 0x0c) == 0x08)
#define CA2_PULSE_OUTPUT(c)		((c & 0x0e) == 0x0a)
#define CA2_FIX_OUTPUT(c)		((c & 0x0c) == 0x0c)
#define CA2_OUTPUT_LEVEL(c)		((c & 0x02) >> 1)
#define CB2_INPUT(c)			(!(c & 0x80))
#define CB2_LOW_TO_HIGH(c)		((c & 0xc0) == 0x40)
#define CB2_HIGH_TO_LOW(c)		((c & 0xc0) == 0x00)
#define CB2_IND_IRQ(c)			((c & 0xa0) == 0x20)
#define CB2_AUTO_HS(c)			((c & 0xc0) == 0x80)
#define CB2_PULSE_OUTPUT(c)		((c & 0xe0) == 0xa0)
#define CB2_FIX_OUTPUT(c)		((c & 0xc0) == 0xc0)
#define CB2_OUTPUT_LEVEL(c)		((c & 0x20) >> 5)

#define PA_LATCH_ENABLE(c)		(c & 0x01)
#define PB_LATCH_ENABLE(c)		(c & 0x02)
#define T1_SET_PB7(c)			(c & 0x80)
#define T1_CONTINUOUS(c)		(c & 0x40)
#define T2_COUNT_PB6(c)			(c & 0x20)

#define INT_CA2		0x01
#define INT_CA1		0x02
#define INT_SR		0x04
#define INT_CB2		0x08
#define INT_CB1		0x10
#define INT_T2		0x20
#define INT_T1		0x40
#define INT_ANY		0x80

struct via6522_state
{
	UINT8 out_a, out_b, in_a, in_b;
	UINT8 ddr_a, ddr_b, latch_a, latch_b;
	UINT8 pcr, acr, ier, ifr, sr;
	UINT8 t1ll, t1lh, t2ll, t2lh, t2cl, t2ch;
	UINT8 in_ca1, in_ca2, in_cb1, in_cb2;
	UINT8 out_ca2, out_cb2;
	UINT8 t1_pb7, t1_active, t2_active;
	INT32 t1_value;
	INT32 t2_start;
	INT64 t1_time, t1_next;
	INT64 t2_load, t2_next;
};

static via6522_state via[VIA6522_MAX];
static const via6522_interface *via_intf[VIA6522_MAX];
static INT32 (*via_cycles[VIA6522_MAX])();
static INT32 via_count = 0;

static INT64 via_now(INT32 num)
{
	return via_cycles[num]();
}

static void via_timer_changed(INT32 num)
{
	if (via_intf[num]->timer_changed) via_intf[num]->timer_changed();
}

static void output_irq(INT32 num)
{
	via6522_state *v = &via[num];

	if (v->ier & v->ifr & 0x7f) {
		if ((v->ifr & INT_ANY) == 0) {
			v->ifr |= INT_ANY;
			if (via_intf[num]->irq) via_intf[num]->irq(1);
		}
	} else {
		if (v->ifr & INT_ANY) {
			v->ifr &= ~INT_ANY;
			if (via_intf[num]->irq) via_intf[num]->irq(0);
		}
	}
}

static void set_int(INT32 num, UINT8 data)
{
	if (!(via[num].ifr & data)) {
		via[num].ifr |= data;
		output_irq(num);
	}
}

static void clear_int(INT32 num, UINT8 data)
{
	if (via[num].ifr & data) {
		via[num].ifr &= ~data;
		output_irq(num);
	}
}

static void clr_pa_int(INT32 num)
{
	clear_int(num, INT_CA1 | ((!CA2_IND_IRQ(via[num].pcr)) ? INT_CA2 : 0));
}

static void clr_pb_int(INT32 num)
{
	clear_int(num, INT_CB1 | ((!CB2_IND_IRQ(via[num].pcr)) ? INT_CB2 : 0));
}

static UINT8 input_pa(INT32 num)
{
	via6522_state *v = &via[num];

	if (via_intf[num]->in_a) {
		return (v->in_a & ~v->ddr_a & via_intf[num]->in_a()) | (v->out_a & v->ddr_a);
	}

	return (v->out_a | ~v->ddr_a) & v->in_a;
}

static UINT8 input_pb(INT32 num)
{
	via6522_state *v = &via[num];
	UINT8 pb = v->in_b & ~v->ddr_b;

	if (v->ddr_b != 0xff && via_intf[num]->in_b) {
		pb &= via_intf[num]->in_b();
	}

	pb |= v->out_b & v->ddr_b;

	if (T1_SET_PB7(v->acr)) pb = (pb & 0x7f) | (v->t1_pb7 << 7);

	return pb;
}

UINT8 via6522_read_pa(INT32 num)
{
	via6522_state *v = &via[num];

	return (v->out_a & v->ddr_a) | ~v->ddr_a;
}

UINT8 via6522_read_pb(INT32 num)
{
	via6522_state *v = &via[num];
	UINT8 pb = (v->out_b & v->ddr_b) | ~v->ddr_b;

	if (T1_SET_PB7(v->acr)) pb = (pb & 0x7f) | (v->t1_pb7 << 7);

	return pb;
}

static void output_pa(INT32 num)
{
	if (via_intf[num]->out_a) via_intf[num]->out_a(via6522_read_pa(num));
}

static void output_pb(INT32 num)
{
	if (via_intf[num]->out_b) via_intf[num]->out_b(via6522_read_pb(num));
}

static void set_ca2(INT32 num, INT32 state)
{
	if (via[num].out_ca2 != state) {
		via[num].out_ca2 = state;
		if (via_intf[num]->out_ca2) via_intf[num]->out_ca2(state);
	}
}

static void set_cb2(INT32 num, INT32 state)
{
	if (via[num].out_cb2 != state) {
		via[num].out_cb2 = state;
		if (via_intf[num]->out_cb2) via_intf[num]->out_cb2(state);
	}
}

// ca2 / cb2 handshake on a port access, the one cycle pulse is output at once
static void ca2_handshake(INT32 num)
{
	UINT8 pcr = via[num].pcr;

	if (via[num].out_ca2 && (CA2_PULSE_OUTPUT(pcr) || CA2_AUTO_HS(pcr))) set_ca2(num, 0);
	if (CA2_PULSE_OUTPUT(pcr)) set_ca2(num, 1);
}

static void cb2_handshake(INT32 num)
{
	UINT8 pcr = via[num].pcr;

	if (via[num].out_cb2 && (CB2_PULSE_OUTPUT(pcr) || CB2_AUTO_HS(pcr))) set_cb2(num, 0);
	if (CB2_PULSE_OUTPUT(pcr)) set_cb2(num, 1);
}

static UINT16 get_counter1(INT32 num, INT64 now)
{
	via6522_state *v = &via[num];

	// hold at 0 until the timer event has set the interrupt flag
	if (v->t1_active && v->t1_next <= now) return 0;

	INT64 latch = v->t1ll | (v->t1lh << 8);
	INT64 elapsed = now - v->t1_time;
	INT64 e = elapsed ? (elapsed - 1) : 0;
	INT64 val = (v->t1_value == 0xffff) ? -1 : v->t1_value;

	// reloads in one-shot mode too: latch .. 1, 0, 0xffff, latch
	if (e <= val) return val - e;
	if (e == val + 1) return 0xffff;

	INT64 phase = (e - val - 2) % (latch + 2);

	return (phase <= latch) ? (latch - phase) : 0xffff;
}

static void reanchor_counter1(INT32 num, INT64 now)
{
	via6522_state *v = &via[num];

	UINT16 value = (v->t1_active && v->t1_next <= now) ? 0xffff : get_counter1(num, now);

	v->t1_time = now - 1;
	v->t1_value = value;
}

static UINT16 get_counter2(INT32 num, INT64 now)
{
	via6522_state *v = &via[num];

	if (T2_COUNT_PB6(v->acr)) return v->t2cl | (v->t2ch << 8);

	if (v->t2_active && v->t2_next <= now) return 0;

	INT64 elapsed = now - v->t2_load;
	INT64 t = elapsed ? (elapsed - 1) : 0;

	return (v->t2_start - t) & 0xffff;
}

static void counter2_decrement(INT32 num)
{
	via6522_state *v = &via[num];

	if (!T2_COUNT_PB6(v->acr)) return;

	if (v->t2cl-- != 0) return;
	if (v->t2ch-- != 0) return;

	// underflow causes only one interrupt between t2ch writes
	if (v->t2_active) {
		v->t2_active = 0;
		set_int(num, INT_T2);
	}
}

UINT8 via6522_read(INT32 num, INT32 offset)
{
	via6522_state *v = &via[num];

	switch (offset & 0x0f)
	{
		case 0x00: {
			UINT8 val = PB_LATCH_ENABLE(v->acr) ? v->latch_b : input_pb(num);
			clr_pb_int(num);
			return val;
		}

		case 0x01: {
			UINT8 val = PA_LATCH_ENABLE(v->acr) ? v->latch_a : input_pa(num);
			clr_pa_int(num);
			ca2_handshake(num);
			return val;
		}

		case 0x0f:
			return PA_LATCH_ENABLE(v->acr) ? v->latch_a : input_pa(num);

		case 0x02: return v->ddr_b;
		case 0x03: return v->ddr_a;

		case 0x04:
			clear_int(num, INT_T1);
			return get_counter1(num, via_now(num)) & 0xff;

		case 0x05: return get_counter1(num, via_now(num)) >> 8;
		case 0x06: return v->t1ll;
		case 0x07: return v->t1lh;

		case 0x08:
			clear_int(num, INT_T2);
			return get_counter2(num, via_now(num)) & 0xff;

		case 0x09: return get_counter2(num, via_now(num)) >> 8;

		case 0x0a:
			clear_int(num, INT_SR);
			return v->sr;

		case 0x0b: return v->acr;
		case 0x0c: return v->pcr;
		case 0x0d: return v->ifr;
		case 0x0e: return v->ier | 0x80;
	}

	return 0;
}

void via6522_write(INT32 num, INT32 offset, UINT8 data)
{
	via6522_state *v = &via[num];

	switch (offset & 0x0f)
	{
		case 0x00:
			v->out_b = data;
			if (v->ddr_b) output_pb(num);
			clr_pb_int(num);
			cb2_handshake(num);
		break;

		case 0x01:
			v->out_a = data;
			if (v->ddr_a) output_pa(num);
			clr_pa_int(num);
			ca2_handshake(num);
		break;

		case 0x0f:
			v->out_a = data;
			if (v->ddr_a) output_pa(num);
		break;

		case 0x02:
			if (data != v->ddr_b) {
				v->ddr_b = data;
				output_pb(num);
			}
		break;

		case 0x03:
			if (data != v->ddr_a) {
				v->ddr_a = data;
				output_pa(num);
			}
		break;

		case 0x04:
		case 0x06:
			reanchor_counter1(num, via_now(num));
			v->t1ll = data;
		break;

		case 0x07:
			reanchor_counter1(num, via_now(num));
			v->t1lh = data;
			clear_int(num, INT_T1);
		break;

		case 0x05: {
			INT64 now = via_now(num);
			v->t1lh = data;
			clear_int(num, INT_T1);
			v->t1_pb7 = T1_SET_PB7(v->acr) ? 0 : 1;
			if (T1_SET_PB7(v->acr)) output_pb(num);
			v->t1_time = now;
			v->t1_value = v->t1ll | (v->t1lh << 8);
			v->t1_next = now + v->t1_value + 2;
			v->t1_active = 1;
			via_timer_changed(num);
		}
		break;

		case 0x08:
			v->t2ll = data;
		break;

		case 0x09:
			v->t2ch = v->t2lh = data;
			v->t2cl = v->t2ll;
			clear_int(num, INT_T2);
			v->t2_active = 1;
			if (!T2_COUNT_PB6(v->acr)) {
				INT64 now = via_now(num);
				v->t2_start = v->t2ll | (v->t2lh << 8);
				v->t2_load = now;
				v->t2_next = now + v->t2_start + 2;
				via_timer_changed(num);
			} else {
				v->t2_next = VIA6522_TIME_NEVER;
			}
		break;

		case 0x0a:
			v->sr = data;
			clear_int(num, INT_SR);
		break;

		case 0x0b: {
			INT64 now = via_now(num);
			UINT16 counter2 = get_counter2(num, now);
			INT32 was_pb6 = T2_COUNT_PB6(v->acr) ? 1 : 0;

			if (!PA_LATCH_ENABLE(v->acr) && PA_LATCH_ENABLE(data)) v->latch_a = input_pa(num);
			if (!PB_LATCH_ENABLE(v->acr) && PB_LATCH_ENABLE(data)) v->latch_b = input_pb(num);

			v->acr = data;
			output_pb(num);

			// the counter carries its value across a clock source change
			if ((T2_COUNT_PB6(v->acr) ? 1 : 0) != was_pb6)
			{
				if (T2_COUNT_PB6(v->acr)) {
					counter2 = (counter2 - 1) & 0xffff;
					v->t2cl = counter2 & 0xff;
					v->t2ch = counter2 >> 8;
					v->t2_next = VIA6522_TIME_NEVER;
				} else {
					v->t2_start = counter2;
					v->t2_load = now;
					v->t2_next = v->t2_active ? (now + counter2 + 2) : VIA6522_TIME_NEVER;
				}
			}

			via_timer_changed(num);
		}
		break;

		case 0x0c:
			v->pcr = data;
			if (CA2_FIX_OUTPUT(data)) set_ca2(num, CA2_OUTPUT_LEVEL(data));
			if (CB2_FIX_OUTPUT(data)) set_cb2(num, CB2_OUTPUT_LEVEL(data));
		break;

		case 0x0d:
			clear_int(num, data & 0x7f);
		break;

		case 0x0e:
			if (data & 0x80) {
				v->ier |= data & 0x7f;
			} else {
				v->ier &= ~(data & 0x7f);
			}
			output_irq(num);
		break;
	}
}

void via6522_write_pa(INT32 num, UINT8 data)
{
	via[num].in_a = data;
}

void via6522_set_pa_line(INT32 num, INT32 line, INT32 state)
{
	if (state) {
		via[num].in_a |= (1 << line);
	} else {
		via[num].in_a &= ~(1 << line);
	}
}

void via6522_write_pb(INT32 num, UINT8 data)
{
	if (!(data & 0x40) && (via[num].in_b & 0x40)) counter2_decrement(num);

	via[num].in_b = data;
}

void via6522_set_pb_line(INT32 num, INT32 line, INT32 state)
{
	UINT8 data = via[num].in_b;

	if (state) {
		data |= (1 << line);
	} else {
		data &= ~(1 << line);
	}

	via6522_write_pb(num, data);
}

void via6522_write_ca1(INT32 num, INT32 state)
{
	via6522_state *v = &via[num];

	state = state ? 1 : 0;

	if (v->in_ca1 != state)
	{
		v->in_ca1 = state;

		if ((state && CA1_LOW_TO_HIGH(v->pcr)) || (!state && !CA1_LOW_TO_HIGH(v->pcr)))
		{
			if (PA_LATCH_ENABLE(v->acr)) v->latch_a = input_pa(num);

			set_int(num, INT_CA1);

			if (!v->out_ca2 && CA2_AUTO_HS(v->pcr)) set_ca2(num, 1);
		}
	}
}

void via6522_write_ca2(INT32 num, INT32 state)
{
	via6522_state *v = &via[num];

	state = state ? 1 : 0;

	if (v->in_ca2 != state)
	{
		v->in_ca2 = state;

		if (CA2_INPUT(v->pcr)) {
			if ((state && CA2_LOW_TO_HIGH(v->pcr)) || (!state && CA2_HIGH_TO_LOW(v->pcr))) {
				set_int(num, INT_CA2);
			}
		}
	}
}

void via6522_write_cb1(INT32 num, INT32 state)
{
	via6522_state *v = &via[num];

	state = state ? 1 : 0;

	if (v->in_cb1 != state)
	{
		v->in_cb1 = state;

		if ((state && CB1_LOW_TO_HIGH(v->pcr)) || (!state && !CB1_LOW_TO_HIGH(v->pcr)))
		{
			if (PB_LATCH_ENABLE(v->acr)) v->latch_b = input_pb(num);

			set_int(num, INT_CB1);

			if (!v->out_cb2 && CB2_AUTO_HS(v->pcr)) set_cb2(num, 1);
		}
	}
}

void via6522_write_cb2(INT32 num, INT32 state)
{
	via6522_state *v = &via[num];

	state = state ? 1 : 0;

	if (v->in_cb2 != state)
	{
		v->in_cb2 = state;

		if (CB2_INPUT(v->pcr)) {
			if ((state && CB2_LOW_TO_HIGH(v->pcr)) || (!state && CB2_HIGH_TO_LOW(v->pcr))) {
				set_int(num, INT_CB2);
			}
		}
	}
}

INT64 via6522_next_event(INT32 num)
{
	via6522_state *v = &via[num];

	return (v->t1_next < v->t2_next) ? v->t1_next : v->t2_next;
}

void via6522_update(INT32 num)
{
	via6522_state *v = &via[num];
	INT64 now = via_now(num);

	while (v->t1_next <= now)
	{
		if (T1_SET_PB7(v->acr)) {
			v->t1_pb7 ^= 1;
			output_pb(num);
		}

		if (T1_CONTINUOUS(v->acr)) {
			v->t1_next += (v->t1ll | (v->t1lh << 8)) + 2;
		} else {
			v->t1_active = 0;
			v->t1_next = VIA6522_TIME_NEVER;
		}

		set_int(num, INT_T1);
	}

	if (v->t2_next <= now)
	{
		v->t2_active = 0;
		v->t2_next = VIA6522_TIME_NEVER;
		set_int(num, INT_T2);
	}
}

void via6522_new_frame(INT32 num, INT32 nCycles)
{
	via6522_state *v = &via[num];

	v->t1_time -= nCycles;
	v->t2_load -= nCycles;
	if (v->t1_next != VIA6522_TIME_NEVER) v->t1_next -= nCycles;
	if (v->t2_next != VIA6522_TIME_NEVER) v->t2_next -= nCycles;
}

INT32 via6522_irq_state(INT32 num)
{
	return (via[num].ifr & INT_ANY) ? 1 : 0;
}

void via6522_reset(INT32 num)
{
	via6522_state *v = &via[num];

	v->out_a = 0;
	v->ddr_a = 0;
	v->latch_a = 0;
	v->out_b = 0;
	v->ddr_b = 0;
	v->latch_b = 0;

	v->pcr = 0;
	v->acr = 0;
	v->ier = 0;

	// reset clears ifr and ier, keep int_any so output_irq() releases the irq if it was asserted
	v->ifr &= INT_ANY;
	output_irq(num);

	v->t1_active = 0;
	v->t1_pb7 = 1;
	v->t2_active = 0;
	v->t1_next = VIA6522_TIME_NEVER;
	v->t2_next = VIA6522_TIME_NEVER;

	output_pa(num);
	output_pb(num);

	v->out_ca2 = 1;
	v->out_cb2 = 1;
	if (via_intf[num]->out_ca2) via_intf[num]->out_ca2(1);
	if (via_intf[num]->out_cb2) via_intf[num]->out_cb2(1);
}

void via6522_init(INT32 num, INT32 (*pCPUTotalCycles)(), const via6522_interface *intf)
{
	if (num >= VIA6522_MAX) return;

	static const via6522_interface dummy_intf = { NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL };

	memset (&via[num], 0, sizeof(via[num]));

	via_intf[num] = intf ? intf : &dummy_intf;
	via_cycles[num] = pCPUTotalCycles;

	via[num].in_a = 0xff;
	via[num].in_b = 0xff;
	via[num].t1_next = VIA6522_TIME_NEVER;
	via[num].t2_next = VIA6522_TIME_NEVER;

	if (num >= via_count) via_count = num + 1;
}

void via6522_exit()
{
	for (INT32 i = 0; i < VIA6522_MAX; i++) {
		via_intf[i] = NULL;
		via_cycles[i] = NULL;
	}

	via_count = 0;
}

void via6522_scan(INT32 nAction, INT32 *)
{
	if (nAction & ACB_VOLATILE) {
		for (INT32 i = 0; i < via_count; i++) {
			ScanVar(&via[i], sizeof(via6522_state), "VIA 6522");
		}
	}
}
