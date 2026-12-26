// Signetics 2636 Programmable Video Interface
// Based on MAME device by Vas Crabb

// not emulated: sound, a/d pots, interrupt output

#include "burnint.h"
#include "s2636.h"

#define OBJ_COUNT			4
#define OBJ_WIDTH			8
#define OBJ_HEIGHT			10

#define BG_START_X			32
#define BG_START_Y			20
#define BG_WIDTH			(8 * 16)
#define BG_HEIGHT			200

#define SCORE_DIGITS		4
#define SCORE_HEIGHT		20

#define OFFS_HC				0x0a
#define OFFS_HCB			0x0b
#define OFFS_VC				0x0c
#define OFFS_VCB			0x0d

#define OFFS_VBAR_DEF		0x80
#define OFFS_HBAR_DEF		0xa8

#define REG_OBJ_SIZE		0xc0
#define REG_OBJ_CLR_1_2		0xc1
#define REG_SCORE_FMT		0xc3
#define REG_BG_ENB_CLR		0xc6
#define REG_SCORE_1_2		0xc8
#define REG_COL_BG_CMPL		0xca
#define REG_VBL_COL_OBJ		0xcb

struct s2636_chip
{
	UINT8 regs[0x100];

	INT32 width;
	INT32 height;
	INT32 x_offset;
	INT32 y_offset;
	UINT8 *bitmap;

	// display state of the objects, set up again at the start of each frame
	INT32 obj_cnt[OBJ_COUNT];
	bool obj_disp[OBJ_COUNT];
	bool obj_dup[OBJ_COUNT];
};

static s2636_chip chips[S2636_MAX_CHIPS];

static const INT32 obj_offs[OBJ_COUNT] = { 0x00, 0x10, 0x20, 0x40 };

static const INT32 score_start_x[2][SCORE_DIGITS] = { { 48, 64, 96, 112 }, { 48, 64, 80, 96 } };
static const INT32 score_start_y[2] = { 20, 200 };

static const UINT16 score_font[16][5] = {
	{ 0x0fff, 0x0f0f, 0x0f0f, 0x0f0f, 0x0fff },
	{ 0x0f00, 0x0f00, 0x0f00, 0x0f00, 0x0f00 },
	{ 0x0fff, 0x0f00, 0x0fff, 0x000f, 0x0fff },
	{ 0x0fff, 0x0f00, 0x0fff, 0x0f00, 0x0fff },
	{ 0x0f0f, 0x0f0f, 0x0fff, 0x0f00, 0x0f00 },
	{ 0x0fff, 0x000f, 0x0fff, 0x0f00, 0x0fff },
	{ 0x0fff, 0x000f, 0x0fff, 0x0f0f, 0x0fff },
	{ 0x0fff, 0x0f00, 0x0f00, 0x0f00, 0x0f00 },
	{ 0x0fff, 0x0f0f, 0x0fff, 0x0f0f, 0x0fff },
	{ 0x0fff, 0x0f0f, 0x0fff, 0x0f00, 0x0fff },
	{ 0, 0, 0, 0, 0 },
	{ 0, 0, 0, 0, 0 },
	{ 0, 0, 0, 0, 0 },
	{ 0, 0, 0, 0, 0 },
	{ 0, 0, 0, 0, 0 },
	{ 0, 0, 0, 0, 0 }
};

void s2636_init(INT32 chip, INT32 width, INT32 height, INT32 y_offset, INT32 x_offset)
{
	s2636_chip *c = &chips[chip];

	memset(c, 0, sizeof(*c));

	c->width = width;
	c->height = height;
	c->y_offset = y_offset;
	c->x_offset = x_offset;
	c->bitmap = (UINT8*)BurnMalloc(width * height);
}

void s2636_exit()
{
	for (INT32 i = 0; i < S2636_MAX_CHIPS; i++) {
		BurnFree(chips[i].bitmap);
	}

	memset(chips, 0, sizeof(chips));
}

void s2636_reset()
{
	for (INT32 i = 0; i < S2636_MAX_CHIPS; i++) {
		memset(chips[i].regs, 0, sizeof(chips[i].regs));
	}
}

void s2636_scan(INT32 nAction, INT32 *)
{
	if (nAction & ACB_VOLATILE) {
		for (INT32 i = 0; i < S2636_MAX_CHIPS; i++) {
			if (chips[i].bitmap == NULL) continue;

			ScanVar(chips[i].regs, sizeof(chips[i].regs), "S2636 Regs");
		}
	}
}

static inline UINT8 mask_offset(UINT8 offset)
{
	return offset & (((offset & 0xc0) == 0xc0) ? 0xcf : 0xff);
}

UINT8 s2636_read(INT32 chip, UINT8 offset)
{
	offset = mask_offset(offset);

	UINT8 ret = chips[chip].regs[offset];

	// collision/completion/vreset flags are cleared on read
	if (offset == REG_COL_BG_CMPL || offset == REG_VBL_COL_OBJ) {
		chips[chip].regs[offset] = 0;
	}

	return ret;
}

void s2636_write(INT32 chip, UINT8 offset, UINT8 data)
{
	chips[chip].regs[mask_offset(offset)] = data;
}

static void draw_score(s2636_chip *c, UINT8 *row, INT32 line)
{
	INT32 score_row = line - c->y_offset - score_start_y[c->regs[REG_SCORE_FMT] & 1];
	if (score_row < 0 || score_row >= SCORE_HEIGHT) return;

	const INT32 *start_x = score_start_x[(c->regs[REG_SCORE_FMT] >> 1) & 1];

	for (INT32 i = 0; i < SCORE_DIGITS; i++)
	{
		INT32 digit = (c->regs[REG_SCORE_1_2 + (i >> 1)] >> ((i & 1) ? 0 : 4)) & 0x0f;
		UINT16 bits = score_font[digit][score_row >> 2];

		for (INT32 x = start_x[i] + c->x_offset; bits && x < c->width; x++, bits >>= 1) {
			if ((bits & 1) && x >= 0) row[x] |= (c->regs[REG_BG_ENB_CLR] & 7) | 0x08;
		}
	}
}

// latch the vertical positions and clear the flags
void s2636_start_frame(INT32 chip)
{
	s2636_chip *c = &chips[chip];

	for (INT32 i = 0; i < OBJ_COUNT; i++) {
		c->obj_cnt[i] = c->regs[obj_offs[i] + OFFS_VC] + c->y_offset;
		c->obj_disp[i] = false;
		c->obj_dup[i] = false;
	}

	c->regs[REG_COL_BG_CMPL] = 0;
	c->regs[REG_VBL_COL_OBJ] = 0;
}

UINT8 *s2636_render_line(INT32 chip, INT32 line)
{
	s2636_chip *c = &chips[chip];
	UINT8 *regs = c->regs;
	UINT8 *row = c->bitmap + line * c->width;

	memset(row, 0, c->width);

	// bits 4-7 are used to mark which objects are present on a pixel
	for (INT32 i = 0; i < OBJ_COUNT; i++)
	{
		if (c->obj_cnt[i] == 0) {
			c->obj_cnt[i] = OBJ_HEIGHT << 3;
			c->obj_disp[i] = true;
		}

		if (!c->obj_disp[i]) {
			c->obj_cnt[i]--;
			continue;
		}

		INT32 inc = 1 << (3 - ((regs[REG_OBJ_SIZE] >> (i * 2)) & 3));
		c->obj_cnt[i] -= inc;

		UINT8 bits = regs[obj_offs[i] + OBJ_HEIGHT - 1 - (c->obj_cnt[i] >> 3)];
		UINT8 color = ((regs[REG_OBJ_CLR_1_2 + (i >> 1)] >> ((i & 1) ? 0 : 3)) & 7) | 0x08 | (0x10 << i);

		INT32 sx = regs[obj_offs[i] + (c->obj_dup[i] ? OFFS_HCB : OFFS_HC)] + c->x_offset;

		for (INT32 x = 0; x < (OBJ_WIDTH << 3) && sx < c->width; x += inc, sx++) {
			if (((bits << (x >> 3)) & 0x80) && sx >= 0) row[sx] |= color;
		}

		// last line of the object? flag completion and get ready for the duplicates
		if (c->obj_cnt[i] == 0) {
			regs[REG_COL_BG_CMPL] |= 0x01 << (3 - i);
			c->obj_cnt[i] = 1 + regs[obj_offs[i] + OFFS_VCB];
			c->obj_disp[i] = false;
			c->obj_dup[i] = true;
		}
	}

	draw_score(c, row, line);

	// background pattern
	bool bg_enable = (regs[REG_BG_ENB_CLR] & 0x08) ? true : false;
	UINT8 bg_color = regs[REG_BG_ENB_CLR] & 0x07;
	UINT8 screen_color = bg_enable ? ((regs[REG_BG_ENB_CLR] >> 4) & 0x07) : 0;

	INT32 bg_row = line - c->y_offset - BG_START_Y;
	bool bg_draw = bg_enable && bg_row >= 0 && bg_row < BG_HEIGHT;
	UINT16 vbar = 0;
	INT32 hbar_width = 0;

	if (bg_draw) {
		INT32 row20 = bg_row % 20;
		INT32 vbar_offs = OFFS_VBAR_DEF + ((bg_row / 20) << 2) + ((row20 >= 2) ? 2 : 0);
		vbar = (regs[vbar_offs] << 8) | regs[vbar_offs + 1];

		UINT8 hbar = regs[OFFS_HBAR_DEF + (bg_row / 40)];
		INT32 stretch = (((bg_row % 40) >= 20) ? 3 : 0) + ((row20 >= 11) ? 2 : (row20 >= 2) ? 1 : 0);

		if (hbar & (1 << stretch))		hbar_width = 8;
		else if ((hbar & 0xc0) == 0xc0)	hbar_width = 4;
		else if ((hbar & 0xc0) == 0x40)	hbar_width = 2;
		else							hbar_width = 1;
	}

	for (INT32 x = 0; x < c->width; x++)
	{
		UINT8 pxl = row[x];

		// object to object collisions
		if (pxl & 0xf0) {
			if ((pxl & 0x30) == 0x30) regs[REG_VBL_COL_OBJ] |= 0x20;
			if ((pxl & 0x50) == 0x50) regs[REG_VBL_COL_OBJ] |= 0x10;
			if ((pxl & 0x90) == 0x90) regs[REG_VBL_COL_OBJ] |= 0x08;
			if ((pxl & 0x60) == 0x60) regs[REG_VBL_COL_OBJ] |= 0x04;
			if ((pxl & 0xa0) == 0xa0) regs[REG_VBL_COL_OBJ] |= 0x02;
			if ((pxl & 0xc0) == 0xc0) regs[REG_VBL_COL_OBJ] |= 0x01;
		}

		INT32 bg_col = x - c->x_offset - BG_START_X;
		bool bg = bg_draw && bg_col >= 0 && bg_col < BG_WIDTH &&
			(vbar & (1 << (15 - (bg_col >> 3)))) && hbar_width > (bg_col & 7);

		if (bg) {
			// object to background collisions
			if (pxl & 0x10) regs[REG_COL_BG_CMPL] |= 0x80;
			if (pxl & 0x20) regs[REG_COL_BG_CMPL] |= 0x40;
			if (pxl & 0x40) regs[REG_COL_BG_CMPL] |= 0x20;
			if (pxl & 0x80) regs[REG_COL_BG_CMPL] |= 0x10;
		}

		if (pxl & 0x08) {
			row[x] = pxl & 0x0f;
		} else {
			row[x] = bg ? bg_color : screen_color;
		}
	}

	return row;
}

UINT8 *s2636_update(INT32 chip)
{
	s2636_start_frame(chip);

	for (INT32 line = 0; line < chips[chip].height; line++) {
		s2636_render_line(chip, line);
	}

	return chips[chip].bitmap;
}
