// FinalBurn Neo - Sony PlayStation
//
// The console, with its disc from the CD image library (.cue/.bin or .chd): the
// PSX core (CPU, GTE, GPU, MDEC, SPU, DMA, timers) plus the CD-ROM drive
// (psx_cdrom.cpp: data, XA-ADPCM and CD-DA), two pads (digital or DualShock), or
// four with a multitap (DIP), and two memory cards (kept as the game's NVRAM,
// shared by the discs of a multi-disc game).
//
// BIOS (DIP): SCPH-1001 (v2.2, USA), SCPH-5502 (v3.0, Europe / Oceania) or the
// PSP's PlayStation BIOS (v4.5, Japan). The drive reports every disc as one of
// the BIOS's own region, so discs of any region boot. The video timing follows
// the standard the GPU is set to, as on the real console: 50Hz when the BIOS
// or the game picks PAL, 60Hz for NTSC.

#include "tiles_generic.h"
#include "psx_intf.h"
#include "cd_interface.h"
#include "psx_cdrom.h"

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *DrvBios;			// the BIOS in use (the CPU core reads it in place)
static UINT8 *DrvBiosSlot[3];	// as loaded: SCPH-1001, PSP, SCPH-5502
static UINT8 *DrvCard[2];		// memory cards, 128KB each
static UINT32 *DrvPalette;

static UINT8 DrvRecalc;
static INT32 bBiosLoaded[3];
static INT32 nBiosInUse;
static const INT32 nBiosRegion[3] = { 'A', 'I', 'E' };	// what the drive reports with each BIOS
static INT32 nPalTiming;		// frames timed for PAL (50Hz, 314 lines)

static UINT8 DrvJoy1[16];
static UINT8 DrvJoy2[16];
static UINT8 DrvJoy3[16];
static UINT8 DrvJoy4[16];
static UINT8 DrvAnalogBtn[4];	// DualShock "ANALOG" mode buttons
static UINT8 DrvAnalogBtnPrev[4];
static UINT8 DrvDips[2];
static UINT8 DrvReset;
static INT16 DrvAnalog[16];		// LX LY RX RY for each player
static UINT16 DrvButtons[4];	// active low, pad bit order

#define CARD_SIZE		0x20000

// ---------------------------------------------------------------------------
// Inputs
//
// pad bits (active low): 0 Select, 1 L3, 2 R3, 3 Start, 4 Up, 5 Right, 6 Down,
// 7 Left, 8 L2, 9 R2, 10 L1, 11 R1, 12 Triangle, 13 Circle, 14 Cross, 15 Square

#define PAD(n, joy) \
	{"P" #n " Up",			BIT_DIGITAL,	joy + 4,	"p" #n " up"		}, \
	{"P" #n " Down",		BIT_DIGITAL,	joy + 6,	"p" #n " down"		}, \
	{"P" #n " Left",		BIT_DIGITAL,	joy + 7,	"p" #n " left"		}, \
	{"P" #n " Right",		BIT_DIGITAL,	joy + 5,	"p" #n " right"		}, \
	{"P" #n " Cross",		BIT_DIGITAL,	joy + 14,	"p" #n " fire 1"	}, \
	{"P" #n " Circle",		BIT_DIGITAL,	joy + 13,	"p" #n " fire 2"	}, \
	{"P" #n " Square",		BIT_DIGITAL,	joy + 15,	"p" #n " fire 3"	}, \
	{"P" #n " Triangle",	BIT_DIGITAL,	joy + 12,	"p" #n " fire 4"	}, \
	{"P" #n " L1",			BIT_DIGITAL,	joy + 10,	"p" #n " fire 5"	}, \
	{"P" #n " R1",			BIT_DIGITAL,	joy + 11,	"p" #n " fire 6"	}, \
	{"P" #n " L2",			BIT_DIGITAL,	joy + 8,	"p" #n " fire 7"	}, \
	{"P" #n " R2",			BIT_DIGITAL,	joy + 9,	"p" #n " fire 8"	}, \
	{"P" #n " L3",			BIT_DIGITAL,	joy + 1,	"p" #n " fire 9"	}, \
	{"P" #n " R3",			BIT_DIGITAL,	joy + 2,	"p" #n " fire 10"	}, \
	{"P" #n " Start",		BIT_DIGITAL,	joy + 3,	"p" #n " start"		}, \
	{"P" #n " Select",		BIT_DIGITAL,	joy + 0,	"p" #n " select"	},

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}
static struct BurnInputInfo PsxInputList[] = {
	PAD(1, DrvJoy1)
	A("P1 Left Stick X",	BIT_ANALOG_REL,	&DrvAnalog[0],	"p1 x-axis"		),
	A("P1 Left Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[1],	"p1 y-axis"		),
	A("P1 Right Stick X",	BIT_ANALOG_REL,	&DrvAnalog[2],	"p1 rx-axis"	),
	A("P1 Right Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[3],	"p1 ry-axis"	),
	{"P1 Analog Mode",		BIT_DIGITAL,	DrvAnalogBtn + 0,	"p1 fire 11"	},

	PAD(2, DrvJoy2)
	A("P2 Left Stick X",	BIT_ANALOG_REL,	&DrvAnalog[4],	"p2 x-axis"		),
	A("P2 Left Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[5],	"p2 y-axis"		),
	A("P2 Right Stick X",	BIT_ANALOG_REL,	&DrvAnalog[6],	"p2 rx-axis"	),
	A("P2 Right Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[7],	"p2 ry-axis"	),
	{"P2 Analog Mode",		BIT_DIGITAL,	DrvAnalogBtn + 1,	"p2 fire 11"	},

	PAD(3, DrvJoy3)
	A("P3 Left Stick X",	BIT_ANALOG_REL,	&DrvAnalog[8],	"p3 x-axis"		),
	A("P3 Left Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[9],	"p3 y-axis"		),
	A("P3 Right Stick X",	BIT_ANALOG_REL,	&DrvAnalog[10],	"p3 rx-axis"	),
	A("P3 Right Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[11],	"p3 ry-axis"	),
	{"P3 Analog Mode",		BIT_DIGITAL,	DrvAnalogBtn + 2,	"p3 fire 11"	},

	PAD(4, DrvJoy4)
	A("P4 Left Stick X",	BIT_ANALOG_REL,	&DrvAnalog[12],	"p4 x-axis"		),
	A("P4 Left Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[13],	"p4 y-axis"		),
	A("P4 Right Stick X",	BIT_ANALOG_REL,	&DrvAnalog[14],	"p4 rx-axis"	),
	A("P4 Right Stick Y",	BIT_ANALOG_REL,	&DrvAnalog[15],	"p4 ry-axis"	),
	{"P4 Analog Mode",		BIT_DIGITAL,	DrvAnalogBtn + 3,	"p4 fire 11"	},

	{"Reset",			BIT_DIGITAL,	&DrvReset,		"reset"		},
	{"Dip A",			BIT_DIPSWITCH,	DrvDips + 0,	"dip"		},
	{"Dip B",			BIT_DIPSWITCH,	DrvDips + 1,	"dip"		},
};
#undef A

STDINPUTINFO(Psx)

#define DIP_BIOS_MASK		0x09
#define DIP_BIOS_PSP		0x01
#define DIP_BIOS_EUROPE		0x08
#define DIP_FASTBOOT		0x02
#define DIP_CPU_FAST		0x04
#define DIP_PAD1_ANALOG		0x10	// P2 0x20, P3 0x40, P4 0x80
#define DIP_CARD2_OUT		0x01	// Dip B
#define DIP_MULTITAP1		0x02	// Dip B
#define DIP_MULTITAP2		0x04	// Dip B

static struct BurnDIPInfo PsxDIPList[] =
{
	DIP_OFFSET(0x55)
	{0x00, 0xff, 0xff, 0xf0, NULL						},	// all pads: DualShock
	{0x01, 0xff, 0xff, 0x01, NULL						},

	{0   , 0xfe, 0   ,    3, "BIOS"						},
	{0x00, 0x01, 0x09, 0x00, "SCPH-1001 (v2.2, USA)"	},
	{0x00, 0x01, 0x09, 0x08, "SCPH-5502 (v3.0, Europe / Oceania)"},
	{0x00, 0x01, 0x09, 0x01, "PSP (v4.5, Japan, enhanced)"},

	{0   , 0xfe, 0   ,    2, "Skip the BIOS intro"		},
	{0x00, 0x01, 0x02, 0x00, "Off"						},
	{0x00, 0x01, 0x02, 0x02, "On"						},

	{0   , 0xfe, 0   ,    2, "CPU speed"				},
	{0x00, 0x01, 0x04, 0x00, "Normal"					},
	{0x00, 0x01, 0x04, 0x04, "Fast"						},

	{0   , 0xfe, 0   ,    3, "Multitap (4 players)"		},
	{0x01, 0x01, 0x06, 0x00, "Off"						},
	{0x01, 0x01, 0x06, 0x02, "Port 1 (most games)"		},
	{0x01, 0x01, 0x06, 0x04, "Port 2 (P1 on port 1)"	},

	{0   , 0xfe, 0   ,    2, "Player 1 controller"		},
	{0x00, 0x01, 0x10, 0x00, "Digital pad"				},
	{0x00, 0x01, 0x10, 0x10, "DualShock (rumble, analog)"},

	{0   , 0xfe, 0   ,    2, "Player 2 controller"		},
	{0x00, 0x01, 0x20, 0x00, "Digital pad"				},
	{0x00, 0x01, 0x20, 0x20, "DualShock (rumble, analog)"},

	{0   , 0xfe, 0   ,    2, "Player 3 controller"		},
	{0x00, 0x01, 0x40, 0x00, "Digital pad"				},
	{0x00, 0x01, 0x40, 0x40, "DualShock (rumble, analog)"},

	{0   , 0xfe, 0   ,    2, "Player 4 controller"		},
	{0x00, 0x01, 0x80, 0x00, "Digital pad"				},
	{0x00, 0x01, 0x80, 0x80, "DualShock (rumble, analog)"},

	{0   , 0xfe, 0   ,    2, "Memory card 2"			},
	{0x01, 0x01, 0x01, 0x00, "Inserted"					},
	{0x01, 0x01, 0x01, 0x01, "Empty slot"				},
};

STDDIPINFO(Psx)

// ---------------------------------------------------------------------------
// Pads (digital / DualShock), multitap and memory cards on SIO0

struct port_state {
	UINT8 device;		// 0 none yet, 1 pad, 2 card, 3 multitap (all pads), 0xff ignoring until deselected
	UINT8 step;			// bytes exchanged since select
	UINT8 player;		// device 1: whose pad
	UINT8 tap_all;		// the next read returns all four pads
	UINT8 tap_error;	// the read of all pads was refused
	UINT8 tap_done;		// the last access was a complete read of all pads
	UINT8 tap_tx[4][8];	// what the next read of all pads sends to each of them
	UINT8 tap_rx[4][8];	// what they returned
};

struct pad_state {
	UINT8 unused;		// (keeps the savestate layout)
	UINT8 step;			// bytes exchanged with this pad
	UINT8 cmd;
	UINT8 analog;		// DualShock in analog mode
	UINT8 config;		// DualShock in configuration mode
	UINT8 locked;
	UINT8 param[8];		// bytes sent (from step 3)
	UINT8 rumble_map[6];	// 0x4d: what each byte sent with a read drives (0x00 small motor, 0x01 large motor, 0xff nothing)
	UINT8 motor_small;		// on / off
	UINT8 motor_large;		// speed 0x00-0xff
	UINT8 legacy_rumble;	// old style rumble (without 0x4d), enabled by the first byte of the read
};

struct card_state {
	UINT8 flag;			// 0x08: not written since power on
	UINT8 cmd;
	UINT8 msb, lsb;
	UINT8 chk;
	UINT8 prev;
	UINT8 data[128];
};

static port_state sio[2];
static pad_state pad[4];	// by player
static card_state card[2];

// the player whose pad is in a slot (0-3 = A-D, a pad straight on a port counts as slot A), -1 = empty
static INT32 slot_player(INT32 port, INT32 slot)
{
	if (DrvDips[1] & DIP_MULTITAP1) {			// P1-P4 on port 1
		return (port == 0) ? slot : -1;
	}
	if (DrvDips[1] & DIP_MULTITAP2) {			// P1 on port 1, P2-P4 on port 2
		if (port == 0) return (slot == 0) ? 0 : -1;
		return (slot < 3) ? (slot + 1) : -1;
	}
	return (slot == 0) ? port : -1;
}

static INT32 port_has_multitap(INT32 port) { return DrvDips[1] & (port ? DIP_MULTITAP2 : DIP_MULTITAP1); }
static INT32 player_connected(INT32 player) { return player < 2 || (DrvDips[1] & (DIP_MULTITAP1 | DIP_MULTITAP2)); }
static INT32 pad_is_dualshock(INT32 player) { return DrvDips[0] & (DIP_PAD1_ANALOG << player); }

static UINT8 pad_id(INT32 player)
{
	if (pad[player].config) return 0xf3;
	return pad[player].analog ? 0x73 : 0x41;
}

static UINT8 stick(INT32 player, INT32 n)
{
	return ProcessAnalog(DrvAnalog[player * 4 + n], 0, INPUT_DEADZONE, 0x00, 0xff);
}

// reply for byte 'step' (0-based, step >= 2) of a pad exchange
static UINT8 pad_reply(INT32 player, INT32 step, INT32 *last)
{
	pad_state *p = &pad[player];
	const INT32 words = (p->config || p->analog) ? 3 : 1;	// halfwords after 0x5a
	const INT32 total = 3 + words * 2;					// bytes in the exchange

	*last = (step >= total - 1);

	if (step == 2) return 0x5a;

	const INT32 i = step - 3;	// data byte index
	const UINT16 b = DrvButtons[player];

	switch (p->cmd) {
		case 0x42:
		case 0x43:
			if (p->cmd == 0x43 && p->config) return 0x00;
			if (i == 0) return b & 0xff;
			if (i == 1) return b >> 8;
			if (i == 2) return stick(player, 2);	// right X
			if (i == 3) return stick(player, 3);	// right Y
			if (i == 4) return stick(player, 0);	// left X
			if (i == 5) return stick(player, 1);	// left Y
			return 0xff;

		case 0x45: {
			static const UINT8 r[6] = { 0x01, 0x02, 0x00, 0x02, 0x01, 0x00 };
			return (i == 2) ? p->analog : r[i];
		}

		case 0x46: {
			static const UINT8 r0[6] = { 0x00, 0x00, 0x01, 0x02, 0x00, 0x0a };
			static const UINT8 r1[6] = { 0x00, 0x00, 0x01, 0x01, 0x01, 0x14 };
			return (p->param[0] == 1) ? r1[i] : r0[i];
		}

		case 0x47: {
			static const UINT8 r[6] = { 0x00, 0x00, 0x02, 0x00, 0x01, 0x00 };
			return r[i];
		}

		case 0x4c: {
			static const UINT8 r0[6] = { 0x00, 0x00, 0x00, 0x04, 0x00, 0x00 };
			static const UINT8 r1[6] = { 0x00, 0x00, 0x00, 0x07, 0x00, 0x00 };
			return (p->param[0] == 1) ? r1[i] : r0[i];
		}

		case 0x4d:
			return p->rumble_map[i];

		default:
			return 0x00;
	}
}

static void pad_command_done(INT32 player)
{
	pad_state *p = &pad[player];

	switch (p->cmd) {
		case 0x43:
			p->config = (p->param[0] == 1);
		break;

		case 0x44:
			if (p->config) {
				p->analog = (p->param[0] == 1);
				p->locked = (p->param[1] == 3);
			}
		break;

		case 0x4d:
			memcpy(p->rumble_map, p->param, 6);
			p->motor_small = p->motor_large = 0;
		break;
	}
}

static INT32 pad_rumble_mapped(INT32 player)
{
	for (INT32 i = 0; i < 6; i++) {
		if (pad[player].rumble_map[i] != 0xff) return 1;
	}
	return 0;
}

static void pad_motor_byte(INT32 player, INT32 i, UINT8 data)
{
	pad_state *p = &pad[player];

	if (pad_rumble_mapped(player)) {
		// DualShock: mapped by command 0x4d
		switch (p->rumble_map[i]) {
			case 0x00: p->motor_small = data & 0x01; break;
			case 0x01: p->motor_large = data; break;
		}
		return;
	}

	// earlier games: 0x40 in the first byte enables both motors, its bit 0 is the
	// small one, the second byte the large one's speed
	if (i == 0) {
		p->legacy_rumble = (data & 0xc0) == 0x40;
		p->motor_small = p->legacy_rumble ? (data & 0x01) : 0;
		if (!p->legacy_rumble) p->motor_large = 0;
	}
	if (i == 1) {
		p->motor_large = p->legacy_rumble ? data : 0;
	}
}

static INT32 pad_accepts(INT32 player, UINT8 cmd)
{
	// a digital pad only knows the read command
	if (!pad_is_dualshock(player)) return cmd == 0x42;

	// configuration commands need configuration mode (0x42 / 0x43 always work)
	return cmd == 0x42 || cmd == 0x43 || pad[player].config;
}

// *ack = 0: the exchange is over (or refused)
static UINT8 pad_xfer(INT32 player, UINT8 data, INT32 *ack)
{
	pad_state *p = &pad[player];
	const INT32 step = p->step++;

	if (step == 1) {
		p->cmd = data;
		memset(p->param, 0, sizeof(p->param));

		if (!pad_accepts(player, data)) {
			*ack = 0;
			return 0xff;
		}
		*ack = 1;
		return pad_id(player);
	}

	if (step >= 3 && step - 3 < 8) p->param[step - 3] = data;

	// motors: the bytes sent along with a read
	if (p->cmd == 0x42 && step >= 3 && step - 3 < 6 && pad_is_dualshock(player)) {
		pad_motor_byte(player, step - 3, data);
	}

	INT32 last = 0;
	UINT8 r = pad_reply(player, step, &last);
	if (last) pad_command_done(player);
	*ack = !last;
	return r;
}

// Multitap, read of all four pads. A pad read with bit 0 of its third byte set
// makes the next read return, after the multitap's ID (0x80 0x5a), 8 bytes for
// each slot: ID, buttons and sticks, 0xff where there is nothing. The bytes sent
// meanwhile are the commands (read, configuration, motors) the pads get in the
// next read of this kind, if it follows directly; otherwise they get plain
// reads. When a pad refuses its command the exchange ends after 4 bytes (this
// is what happens every other time when a game asks for all pads on every read
// and sends only zeros).
static UINT8 tap_xfer(INT32 port, UINT8 data, INT32 *ack)
{
	port_state *s = &sio[port];
	const INT32 step = s->step++;

	*ack = 1;

	if (step == 1) {
		s->tap_error = (data != 0x42);
		return 0x80;
	}
	if (step == 2) {
		s->tap_all = data & 0x01;
		return 0x5a;
	}

	const INT32 i = step - 3;

	if (i == 0) {
		memset(s->tap_rx, 0xff, sizeof(s->tap_rx));

		for (INT32 slot = 0; slot < 4; slot++) {
			const INT32 player = slot_player(port, slot);
			if (player >= 0 && !pad_accepts(player, s->tap_tx[slot][0])) s->tap_error = 1;
		}

		if (s->tap_error) {
			*ack = 0;
			return pad_id(slot_player(port, 0));
		}

		for (INT32 slot = 0; slot < 4; slot++) {
			const INT32 player = slot_player(port, slot);
			if (player < 0) continue;

			INT32 more = 1;
			pad[player].step = 1;
			for (INT32 j = 0; j < 8 && more; j++) {
				s->tap_rx[slot][j] = pad_xfer(player, s->tap_tx[slot][j], &more);
			}
		}
	}

	s->tap_tx[i >> 3][i & 7] = data;

	if (i == 31) {
		s->tap_done = 1;
		*ack = 0;
	}

	return s->tap_rx[i >> 3][i & 7];
}

static UINT8 card_xfer(INT32 port, UINT8 data, INT32 *ack)
{
	card_state *c = &card[port];
	const INT32 step = sio[port].step++;
	UINT8 *mem = DrvCard[port];

	*ack = 1;

	if (step == 1) {
		c->cmd = data;
		if (data != 0x52 && data != 0x57 && data != 0x53) {
			sio[port].device = 0xff;
			*ack = 0;
			return 0xff;
		}
		return c->flag;
	}

	if (c->cmd == 0x53) {	// get ID
		static const UINT8 r[] = { 0x5a, 0x5d, 0x5c, 0x5d, 0x04, 0x00, 0x00, 0x80 };
		INT32 i = step - 2;
		if (i >= 7) *ack = 0;
		return (i < 8) ? r[i] : 0xff;
	}

	switch (step) {
		case 2: return 0x5a;
		case 3: return 0x5d;
		case 4: c->msb = data; c->prev = data; return 0x00;
		case 5: c->lsb = data; c->prev = data; c->chk = c->msb ^ c->lsb; return c->msb;
	}

	const UINT32 sector = ((c->msb << 8) | c->lsb) & 0x3ff;
	const INT32 bad = ((c->msb << 8) | c->lsb) > 0x3ff;

	if (c->cmd == 0x52) {	// read
		switch (step) {
			case 6: return 0x5c;
			case 7: return 0x5d;
			case 8: return c->msb;
			case 9: return c->lsb;
		}
		if (step >= 10 && step < 10 + 128) {
			UINT8 d = bad ? 0xff : mem[sector * 128 + (step - 10)];
			c->chk ^= d;
			return d;
		}
		if (step == 138) return c->chk;
		*ack = 0;
		return 0x47;
	}

	// write
	if (step >= 6 && step < 6 + 128) {
		UINT8 r = c->prev;
		c->data[step - 6] = data;
		c->chk ^= data;
		c->prev = data;
		return r;
	}
	if (step == 134) {	// checksum: chk becomes 0 when it matches
		UINT8 r = c->prev;
		c->prev = data;
		c->chk = (data == c->chk) ? 0x00 : 0xff;
		return r;
	}
	if (step == 135) return 0x5c;
	if (step == 136) return 0x5d;

	*ack = 0;
	if (bad) return 0xff;
	if (c->chk != 0x00) return 0x4e;
	memcpy(mem + sector * 128, c->data, 128);
	c->flag = 0x00;
	return 0x47;
}

static UINT8 sio_xfer(INT32 port, UINT8 data, INT32 *ack)
{
	port_state *s = &sio[port];
	UINT8 r = 0xff;

	*ack = 0;

	if (s->step == 0) {
		s->device = 0xff;

		if (data >= 0x01 && data <= 0x04) {
			// 0x02-0x04: slots B-D of a multitap
			const INT32 player = slot_player(port, data - 1);

			if (port_has_multitap(port) && s->tap_all) {
				s->device = 3;		// whatever the slot
			} else if (player >= 0) {
				s->device = 1;
				s->player = player;
				pad[player].step = 1;
			}
		} else if (data == 0x81 && !(port == 1 && (DrvDips[1] & DIP_CARD2_OUT))) {
			s->device = 2;			// (in slot A of a multitap)
		}

		s->step = 1;
		*ack = (s->device != 0xff);
		return 0xff;
	}

	switch (s->device) {
		case 1:
			// the third byte of a read, seen by the multitap
			if (s->step == 2 && port_has_multitap(port)) s->tap_all = data & 0x01;
			s->step++;
			r = pad_xfer(s->player, data, ack);
		break;

		case 2:
			return card_xfer(port, data, ack);

		case 3:
			r = tap_xfer(port, data, ack);
		break;
	}

	if (!*ack) s->device = 0xff;	// nothing more to send

	return r;
}

static void sio_select(INT32 port, INT32 selected)
{
	port_state *s = &sio[port];

	s->device = 0;
	s->step = 0;

	if (selected) {
		if (!s->tap_done) {
			memset(s->tap_tx, 0, sizeof(s->tap_tx));
			for (INT32 i = 0; i < 4; i++) s->tap_tx[i][0] = 0x42;
		}
		s->tap_done = 0;
	}
}

// a formatted, empty card
static void card_format(UINT8 *m)
{
	memset(m, 0, CARD_SIZE);

	m[0] = 'M'; m[1] = 'C';
	for (INT32 f = 1; f < 16; f++) {		// directory: free blocks
		UINT8 *d = m + f * 128;
		d[0] = 0xa0;
		d[8] = 0xff; d[9] = 0xff;
	}
	for (INT32 f = 16; f < 36; f++) {		// no broken sectors
		UINT8 *d = m + f * 128;
		d[0] = d[1] = d[2] = d[3] = 0xff;
		d[8] = 0xff; d[9] = 0xff;
	}
	for (INT32 f = 0; f < 36; f++) {
		UINT8 *d = m + f * 128;
		UINT8 x = 0;
		for (INT32 i = 0; i < 127; i++) x ^= d[i];
		d[127] = x;
	}
	memcpy(m + 63 * 128, m, 128);		// write test frame
}

// ---------------------------------------------------------------------------

static INT32 MemIndex()
{
	UINT8 *Next; Next = AllMem;

	DrvBios			= Next; Next += 0x080000;
	DrvBiosSlot[0]	= Next; Next += 0x080000;
	DrvBiosSlot[1]	= Next; Next += 0x080000;
	DrvBiosSlot[2]	= Next; Next += 0x080000;
	DrvCard[0]		= Next; Next += CARD_SIZE;
	DrvCard[1]		= Next; Next += CARD_SIZE;
	DrvPalette		= (UINT32*)Next; Next += 96 * sizeof(UINT32);

	MemEnd			= Next;

	return 0;
}

static void select_bios()
{
	INT32 want = 0;
	switch (DrvDips[0] & DIP_BIOS_MASK) {
		case DIP_BIOS_PSP:		want = 1; break;
		case DIP_BIOS_EUROPE:	want = 2; break;
	}
	// not in the romset: the first one that is
	for (INT32 i = 0; i < 3 && !bBiosLoaded[want]; i++) want = i;

	nBiosInUse = want;
	memcpy(DrvBios, DrvBiosSlot[want], 0x80000);

	// skip the intro: the shell's entry returns straight to the boot code
	if (DrvDips[0] & DIP_FASTBOOT) {
		const UINT32 patch[2] = { 0x03e00008, 0x00000000 };	// jr ra / nop
		for (INT32 i = 0; i < 2; i++) {
			DrvBios[0x18000 + i * 4 + 0] = patch[i];
			DrvBios[0x18000 + i * 4 + 1] = patch[i] >> 8;
			DrvBios[0x18000 + i * 4 + 2] = patch[i] >> 16;
			DrvBios[0x18000 + i * 4 + 3] = patch[i] >> 24;
		}
	}

	PsxCdromSetRegion(nBiosRegion[nBiosInUse]);
}

static INT32 cpu_hz()
{
	return (DrvDips[0] & DIP_CPU_FAST) ? 33868800 : 22579200;
}

static INT32 nCpuHzInUse;

static INT32 DrvDoReset()
{
	select_bios();

	if (nCpuHzInUse != cpu_hz()) {	// the CPU speed DIP takes effect on reset
		nCpuHzInUse = cpu_hz();
		PsxSetCpuHz(nCpuHzInUse);
	}

	PsxReset();
	PsxCdromReset();

	memset(sio, 0, sizeof(sio));
	memset(pad, 0, sizeof(pad));
	for (INT32 i = 0; i < 4; i++) {
		memset(pad[i].rumble_map, 0xff, 6);
		pad[i].analog = 0;		// a DualShock starts in digital mode
	}
	for (INT32 i = 0; i < 2; i++) {
		card[i].flag = 0x08;
	}

	return 0;
}

static INT32 PsxDrvInit()
{
	BurnAllocMemIndex();

	bBiosLoaded[0] = BurnLoadRom(DrvBiosSlot[0], 0, 1) == 0;
	bBiosLoaded[1] = BurnLoadRom(DrvBiosSlot[1], 1, 1) == 0;
	bBiosLoaded[2] = BurnLoadRom(DrvBiosSlot[2], 2, 1) == 0;
	if (!bBiosLoaded[0] && !bBiosLoaded[1] && !bBiosLoaded[2]) return 1;

	card_format(DrvCard[0]);
	card_format(DrvCard[1]);

	nCpuHzInUse = cpu_hz();
	PsxInit(0x200000, DrvBios, 0x80000, nCpuHzInUse, PSX_GPU_TYPE2, 512);
	PsxSetGpuConsoleFillRate(1);
	PsxGpuSetSnapLeft(2);			// no black line when the picture is a few pixels to the side
	PsxSpuInit(33868800);
	PsxSetSio0Handlers(sio_xfer, sio_select);
	PsxCdromInit('A');

	GenericTilesInit();

	nPalTiming = 0;
	BurnSetRefreshRate(59.826);

	DrvDoReset();

	return 0;
}

static INT32 PsxDrvExit()
{
	GenericTilesExit();

	PsxCdromExit();
	PsxSetSio0Handlers(NULL, NULL);
	PsxExit();

	BurnFreeMemIndex();

	return 0;
}

static void DrvPaletteInit()
{
	for (INT32 i = 0; i < 32; i++) {
		INT32 c = (i << 3) | (i >> 2);
		DrvPalette[i +  0] = BurnHighCol(c, 0, 0, 0);
		DrvPalette[i + 32] = BurnHighCol(0, c, 0, 0);
		DrvPalette[i + 64] = BurnHighCol(0, 0, c, 0);
	}
}

static INT32 PsxDrvDraw()
{
	if (DrvRecalc) {
		DrvPaletteInit();
		DrvRecalc = 0;
	}

	// The output follows the display mode, but only once the mode has settled:
	// the BIOS (and games) switch modes several times in a row with the display
	// off, so changes are ignored while the display is off, and must last a
	// couple of frames. Meanwhile the picture is drawn at the old size.
	static INT32 pend_w = 0, pend_h = 0, pend_frames = 0;
	INT32 w, h;
	PsxGpuGetDisplaySize(&w, &h);

	if (w == nScreenWidth && h == nScreenHeight) {
		pend_frames = 0;
	} else if (!PsxGpuDisplayEnabled()) {
		pend_frames = 0;
	} else if (w != pend_w || h != pend_h) {
		pend_w = w;
		pend_h = h;
		pend_frames = 1;
	} else {
		pend_frames++;
	}

	if (pend_frames >= 2) {
		pend_frames = 0;
		GenericTilesSetClipRaw(0, w, 0, h);
		BurnTransferSetDimensions(w, h);
		BurnDrvSetVisibleSize(w, h);
		ReinitialiseVideo();
		BurnTransferRealloc();
		return 1;
	}

	PsxGpuDrawDirect(pBurnDraw, nBurnPitch, nBurnBpp, nScreenWidth, nScreenHeight, DrvPalette);

	return 0;
}

static INT32 PsxDrvFrame()
{
	if (DrvReset) {
		DrvDoReset();
	}

	PsxNewFrame();
	PsxCdromFrame();

	{
		UINT8 *joys[4] = { DrvJoy1, DrvJoy2, DrvJoy3, DrvJoy4 };

		for (INT32 p = 0; p < 4; p++) {
			UINT8 *joy = joys[p];
			UINT16 b = 0xffff;
			for (INT32 i = 0; i < 16; i++) b ^= (joy[i] & 1) << i;
			if (!pad_is_dualshock(p)) b |= 0x0006;	// no L3 / R3 on a digital pad
			DrvButtons[p] = b;

			// the ANALOG button switches a DualShock between digital and analog mode (unless the game locked it)
			if (DrvAnalogBtn[p] && !DrvAnalogBtnPrev[p] && pad_is_dualshock(p) && !pad[p].locked) {
				pad[p].analog ^= 1;
			}
			DrvAnalogBtnPrev[p] = DrvAnalogBtn[p];

			if (!player_connected(p)) continue;	// (could share a joystick with P1 / P2, leave its motors alone)

			// rumble, refreshed every frame: large motor = strong, small motor = weak
			if (pad_is_dualshock(p)) {
				BurnRumble(p, pad[p].motor_large * 0x101, pad[p].motor_small ? 0xffff : 0);
			} else {
				BurnRumble(p, 0, 0);
			}
		}
	}

	// the video standard the GPU was set to (by the BIOS or the game) times the frame.
	// Reinitialise() rebuilds the frontend's video at once, so the frame buffer we
	// were given is gone: nothing is drawn into it this frame. Its sound follows
	// later, and until then pBurnSoundOut only holds a frame of the old length:
	// nBurnSoundLen keeps that length, the frontend sets the new one.
	INT32 bSkipDraw = 0;
	if (nPalTiming != PsxGpuIsPal()) {
		nPalTiming = PsxGpuIsPal();
		const INT32 nSoundLen = nBurnSoundLen;
		BurnSetRefreshRate(nPalTiming ? 49.761 : 59.826);
		nBurnSoundLen = nSoundLen;
		Reinitialise();
		bSkipDraw = 1;
	}

	const double fps = nPalTiming ? 49.761 : 59.826;
	INT32 nInterleave = nPalTiming ? 314 : 263;
	INT32 nCyclesTotal[1] = { (INT32)(nCpuHzInUse / fps) };
	INT32 nCyclesDone[1] = { 0 };
	INT32 vblank_line = nPalTiming ? 288 : 240;

	PsxSetFrameTiming(nCyclesTotal[0], nInterleave);

	for (INT32 i = 0; i < nInterleave; i++)
	{
		if (i == vblank_line) {
			if (pBurnDraw && !bSkipDraw) PsxDrvDraw();
			PsxVblank();
		}

		CPU_RUN(0, Psx);
	}

	PsxSpuUpdate(pBurnSoundOut, nBurnSoundLen);

	return 0;
}

static INT32 PsxDrvScan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) {
		*pnMin = 0x029702;
	}

	if (nAction & ACB_NVRAM) {
		ScanVar(DrvCard[0], CARD_SIZE, "Memory Card 1");
		if (!(DrvDips[1] & DIP_CARD2_OUT)) ScanVar(DrvCard[1], CARD_SIZE, "Memory Card 2");
	}

	if (nAction & ACB_DRIVER_DATA) {
		PsxScan(nAction);
		PsxCdromScan(nAction);

		SCAN_VAR(pad);
		SCAN_VAR(card);
		SCAN_VAR(nBiosInUse);
		SCAN_VAR(DrvAnalogBtnPrev);
		SCAN_VAR(sio);
	}

	if (nAction & ACB_WRITE) {
		// the BIOS of the state
		if (bBiosLoaded[nBiosInUse]) {
			memcpy(DrvBios, DrvBiosSlot[nBiosInUse], 0x80000);
		}
		PsxCdromSetRegion(nBiosRegion[nBiosInUse]);
	}

	return 0;
}

// ---------------------------------------------------------------------------

static struct BurnRomInfo psxRomDesc[] = {
	{ "scph1001.bin",		0x080000, 0x37157331, BRF_BIOS | BRF_PRG | BRF_OPT },	// SCPH-1001, v2.2 12/04/95 A
	{ "psxonpsp660.bin",	0x080000, 0x5660f34f, BRF_BIOS | BRF_PRG | BRF_OPT },	// PSP firmware 6.60, v4.5 05/25/00 J
	{ "scph5502.bin",		0x080000, 0xd786f0b9, BRF_BIOS | BRF_PRG | BRF_OPT },	// SCPH-5502, v3.0 01/06/97 E
};

STD_ROM_PICK(psx)
STD_ROM_FN(psx)

struct BurnDriver BurnDrvPsx = {
	"psx", NULL, NULL, NULL, "1994",
	"Sony PlayStation\0", "System - media selected separately", "Sony", "PlayStation",
	NULL, NULL, NULL, NULL,
	BDF_GAME_WORKING | BDF_BOARDROM, 4, HARDWARE_SONY_PSX_CONSOLE, GBF_BIOS, 0,
	NULL, psxRomInfo, psxRomName, NULL, NULL, NULL, NULL, PsxInputInfo, PsxDIPInfo,
	PsxDrvInit, PsxDrvExit, PsxDrvFrame, PsxDrvDraw, PsxDrvScan, &DrvRecalc, 0x8000,
	640, 480, 4, 3
};
