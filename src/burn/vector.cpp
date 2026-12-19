// vector.cpp, by iq_132
// anti-aliased vector-beam renderer rewritten dec 2026 (dink)

#include "tiles_generic.h"
#include "math.h"

#define TABLE_SIZE  0x10000

struct vector_line {
	INT32 x;
	INT32 y;
	INT32 color;
	UINT8 intensity;
};

static struct vector_line *vector_table;
struct vector_line *vector_ptr;
static INT32 vector_cnt;
static UINT32 *pBitmap = NULL;
static UINT32 *pPalette = NULL;

static UINT32 *fb = NULL;
static INT32 fb_pitch = 0;		// in pixels
static INT32 fb_direct = 0;

static UINT32 *dirty_mask = NULL;
static INT32 dirty_words = 0;	// per row

static INT32 clip_xmin, clip_xmax; // clipping for the final blit
static INT32 clip_ymin, clip_ymax;

static float vector_scaleX      = 1.00;
static float vector_scaleY      = 1.00;
static INT32 vector_scaleX_int  = 0;
static INT32 vector_scaleY_int  = 0;
static INT32 vector_offsetX     = 0;
static INT32 vector_offsetY     = 0;
static float vector_gamma_corr  = 1.2;
static float vector_intens      = 1.0;
static INT32 vector_antialias   = 1;
static INT32 vector_beam        = 0x0001f65e; // 16.16 beam width

static INT32 vector_rescaled    = 0;

#define CLAMP8(x) do { if (x > 0xff) x = 0xff; if (x < 0) x = 0; } while (0)

static UINT8 gammaLUT[256];

void vector_set_clip(INT32 xmin, INT32 xmax, INT32 ymin, INT32 ymax)
{
	clip_xmin = xmin;
	clip_xmax = xmax;
	clip_ymin = ymin;
	clip_ymax = ymax;
}

void vector_set_gamma(float gamma_corr)
{
	for (INT32 i = 0; i < 256; i++)	{
		INT32 gamma = pow((float)i / 255.0, 1.0 / vector_gamma_corr) * (float)((1 << 8) - 1) + 0.5;
		CLAMP8(gamma);
		gammaLUT[i] = gamma;
	}
}

void vector_set_offsets(INT32 x, INT32 y)
{
	vector_offsetX = x;
	vector_offsetY = y;
}

void vector_set_scale(INT32 x, INT32 y)
{
	vector_scaleX_int = x;
	vector_scaleY_int = y;

	if (x == 0 || x == -1)
		vector_scaleX = 1.00;
	else
		vector_scaleX = (float)nScreenWidth / x;

	if (y == 0 || y == -1)
		vector_scaleY = 1.00;
	else
		vector_scaleY = (float)nScreenHeight / y;
}

static void alloc_bitmap()
{
	BurnFree(pBitmap);
	BurnFree(dirty_mask);

	pBitmap = (UINT32*)BurnMalloc(nScreenWidth * nScreenHeight * sizeof(UINT32));
	memset (pBitmap, 0, nScreenWidth * nScreenHeight * sizeof(UINT32));

	dirty_words = (((nScreenWidth + 31) >> 5) + 31) >> 5;
	dirty_mask = (UINT32*)BurnMalloc(dirty_words * nScreenHeight * sizeof(UINT32));
	memset (dirty_mask, 0, dirty_words * nScreenHeight * sizeof(UINT32));
}

void vector_rescale(INT32 x, INT32 y)
{
	vector_rescaled = 1;
	GenericTilesSetClipRaw(0, x, 0, y);
	BurnTransferSetDimensions(x, y);
	BurnDrvSetVisibleSize(x, y);
	Reinitialise();
	BurnTransferRealloc();

	alloc_bitmap();

	vector_set_clip(0, nScreenWidth, 0, nScreenHeight);

	vector_set_scale(vector_scaleX_int, vector_scaleY_int);

	// This is bit hacky, but thicker lines are more enjoyable at higher resolutions -barbudreadmon
	vector_intens = (y / 480.0); // scale the line thickness to the resolution
}

void vector_resize_callback(INT32 width, INT32 height)
{
	vector_rescale(width, height);
}

void vector_add_point(INT32 x, INT32 y, INT32 color, INT32 intensity)
{
	if (vector_cnt + 1 > (TABLE_SIZE - 2)) return;
	vector_ptr->x = (vector_antialias == 0) ? (((x + 0x8000) >> 16) + vector_offsetX) : (x + (vector_offsetX << 16));
	vector_ptr->y = (vector_antialias == 0) ? (((y + 0x8000) >> 16) + vector_offsetY) : (y + (vector_offsetY << 16));
	vector_ptr->color = color;

	intensity *= vector_intens; // intensity correction
	CLAMP8(intensity);
	vector_ptr->intensity = (vector_antialias == 0) ? gammaLUT[intensity] : intensity;

	vector_cnt++;
	vector_ptr++;
	vector_ptr->color = -1; // mark it as the last one to save some cycles later...
}

static UINT16 sat_scale[766];	// (255 << 8) / m for channel sums above 255

// add two 0x00rrggbb pixels (beams overlapping), if a channel overflows scale all
// three down together so the color keeps its hue instead of clipping toward white/cyan
static inline UINT32 blend_add(UINT32 a, UINT32 b)
{
	if (a == 0) return b;

	INT32 r = ((a >> 16) & 0xff) + ((b >> 16) & 0xff);
	INT32 g = ((a >>  8) & 0xff) + ((b >>  8) & 0xff);
	INT32 l = (a & 0xff) + (b & 0xff);

	INT32 m = (r > g) ? r : g;
	if (l > m) m = l;

	if (m > 0xff) {
		INT32 s = sat_scale[m];
		r = (r * s) >> 8;
		g = (g * s) >> 8;
		l = (l * s) >> 8;
	}

	return (r << 16) | (g << 8) | l;
}

static inline void mark_dirty(INT32 y, INT32 x0, INT32 x1)
{
	UINT32 *m = dirty_mask + y * dirty_words;
	for (INT32 c = x0 >> 5; c <= (x1 >> 5); c++)
		m[c >> 5] |= 1u << (c & 31);
}

static inline void plot(INT32 x, INT32 y, UINT32 rgb)
{
	if ((UINT32)x < (UINT32)nScreenWidth && (UINT32)y < (UINT32)nScreenHeight && rgb) {
		UINT32 *d = &fb[y * fb_pitch + x];
		*d = blend_add(*d, rgb);
		if (!fb_direct) mark_dirty(y, x, x);
	}
}

static void dot_aa(INT32 cx, INT32 cy, const UINT32 *pal, INT32 intensity)
{
	// a beam-wide spot: coverage in x times coverage in y for each pixel it touches
	INT32 r = vector_beam >> 1;
	INT32 x0 = cx - r, x1 = cx + r, y0 = cy - r, y1 = cy + r;

	for (INT32 py = y0 >> 16; py <= (y1 - 1) >> 16; py++)
	{
		INT32 ct = (py << 16) > y0 ? (py << 16) : y0;
		INT32 cb = ((py + 1) << 16) < y1 ? ((py + 1) << 16) : y1;
		INT32 covy = (cb - ct) >> 8; // 0..256

		for (INT32 px = x0 >> 16; px <= (x1 - 1) >> 16; px++)
		{
			INT32 cl = (px << 16) > x0 ? (px << 16) : x0;
			INT32 cr = ((px + 1) << 16) < x1 ? ((px + 1) << 16) : x1;
			INT32 covx = (cr - cl) >> 8; // 0..256

			INT32 level = (((covx * covy) >> 8) * intensity) >> 8;
			if (level > 0xff) level = 0xff;
			plot(px, py, pal[gammaLUT[level]]);
		}
	}
}

static void line_aa(INT32 x0, INT32 y0, INT32 x1, INT32 y1, const UINT32 *pal, INT32 intensity)
{
	INT32 dx = x1 - x0;
	INT32 dy = y1 - y0;

	if (abs(dx) < 0x10000 && abs(dy) < 0x10000) { // shorter than a pixel: draw a spot
		dot_aa((x0 + x1) >> 1, (y0 + y1) >> 1, pal, intensity);
		return;
	}
	INT32 major_x = (abs(dx) >= abs(dy));

	// work in (u = major axis, v = minor axis)
	INT32 u0 = major_x ? x0 : y0, u1 = major_x ? x1 : y1;
	INT32 v0 = major_x ? y0 : x0, v1 = major_x ? y1 : x1;
	INT32 du = u1 - u0, dv = v1 - v0;

	INT32 umax = major_x ? nScreenWidth : nScreenHeight;
	INT32 vmax = major_x ? nScreenHeight : nScreenWidth;

	// slope (16.16) and beam width measured along the minor axis
	INT32 slope = (du != 0) ? (INT32)(((INT64)dv << 16) / du) : 0;
	double fs = slope / 65536.0;
	INT32 width = (INT32)(vector_beam * sqrt(1.0 + fs * fs));

	INT32 step = (du >= 0) ? 1 : -1;
	INT32 us = u0 >> 16;
	INT32 ue = u1 >> 16;
	INT32 count = abs(ue - us) + 1;	// both endpoints, so corners and stroke starts stay filled

	// minor-axis beam center at the middle of the first pixel
	INT32 v = v0 + (INT32)(((INT64)(((us << 16) + 0x8000) - u0) * slope) >> 16);
	INT32 vstep = slope * step;

	// colors for full coverage and for each partial coverage level
	UINT32 full = pal[gammaLUT[intensity]];
	if (full == 0) return;

	for (INT32 i = 0; i < count; i++, us += step, v += vstep)
	{
		if ((UINT32)us >= (UINT32)umax) continue;

		INT32 top = v - (width >> 1);
		INT32 bot = top + width;
		INT32 p0 = top >> 16;
		INT32 p1 = (bot - 1) >> 16;

		if (p1 < 0 || p0 >= vmax) continue;

		if (p0 == p1) { // beam narrower than a pixel here
			INT32 cov = (width >> 8) & 0x1ff; if (cov > 0xff) cov = 0xff;
			UINT32 c = pal[gammaLUT[(cov * intensity) >> 8]];
			if (major_x) plot(us, p0, c); else plot(p0, us, c);
			continue;
		}

		INT32 cov_top = 0x100 - ((top >> 8) & 0xff);		// 1..256
		INT32 cov_bot = ((bot - 1) >> 8 & 0xff) + 1;		// 1..256
		UINT32 c_top = pal[gammaLUT[(cov_top * intensity) >> 8]];
		UINT32 c_bot = pal[gammaLUT[(cov_bot * intensity) >> 8]];

		// partial pixels at both ends (p0, p1), solid core between, clipped to the screen
		INT32 a = (p0 + 1 < 0) ? 0 : p0 + 1;
		INT32 b = (p1 - 1 >= vmax) ? vmax - 1 : p1 - 1;

		if (major_x) {
			// a column
			UINT32 *d = &fb[us];
			if (p0 >= 0) d[p0 * fb_pitch] = blend_add(d[p0 * fb_pitch], c_top);
			for (INT32 p = a; p <= b; p++)
				d[p * fb_pitch] = blend_add(d[p * fb_pitch], full);
			if (p1 < vmax) d[p1 * fb_pitch] = blend_add(d[p1 * fb_pitch], c_bot);

			if (!fb_direct) {
				INT32 ma = (p0 < 0) ? 0 : p0, mb = (p1 >= vmax) ? vmax - 1 : p1;
				for (INT32 p = ma; p <= mb; p++) mark_dirty(p, us, us);
			}
		} else {
			// a row
			UINT32 *d = &fb[us * fb_pitch];
			if (p0 >= 0) d[p0] = blend_add(d[p0], c_top);
			for (INT32 p = a; p <= b; p++)
				d[p] = blend_add(d[p], full);
			if (p1 < vmax) d[p1] = blend_add(d[p1], c_bot);

			if (!fb_direct) mark_dirty(us, (p0 < 0) ? 0 : p0, (p1 >= vmax) ? vmax - 1 : p1);
		}
	}
}

// basic bresenham, used when anti-aliasing is off (coords are whole pixels)
static void line_plain(INT32 x0, INT32 y0, INT32 x1, INT32 y1, UINT32 rgb)
{
	INT32 dx = abs(x1 - x0);
	INT32 dy = abs(y1 - y0);
	INT32 sx = x0 < x1 ? 1 : -1;
	INT32 sy = y0 < y1 ? 1 : -1;
	INT32 err = (dx > dy ? dx : -dy) / 2, e2;

	while (1)
	{
		plot(x0, y0, rgb);

		if (x0 == x1 && y0 == y1) break;

		e2 = err;

		if (e2 > -dx) { err -= dy; x0 += sx; }
		if (e2 <  dy) { err += dx; y0 += sy; }
	}
}

static UINT32 (*pix_cb)(INT32 x, INT32 y, UINT32 color) = NULL;

static UINT32 dummy_pix_cb(INT32 x, INT32 y, UINT32 color)
{
	return color;
}

void vector_set_pix_cb(UINT32 (*cb)(INT32 x, INT32 y, UINT32 color))
{
	pix_cb = cb;
}

void draw_vector(UINT32 *palette)
{
	if (vector_rescaled) {
		// don't draw this time around
		vector_rescaled = 0;
		return;
	}
	struct vector_line *ptr = &vector_table[0];

	INT32 prev_x = 0, prev_y = 0;

	pBurnDrvPalette = pPalette = palette;

	// draw straight to pBurnDraw when it's a plain 32bpp 0x00rrggbb buffer with nothing to clip or filter
	fb_direct = (nBurnBpp == 4) && ((nBurnPitch & 3) == 0) && (pix_cb == dummy_pix_cb) &&
		(clip_xmin <= 0) && (clip_xmax >= nScreenWidth - 1) && (clip_ymin <= 0) && (clip_ymax >= nScreenHeight - 1) &&
		(BurnHighCol(0x12, 0x34, 0x56, 0) == 0x123456) && (BurnHighCol(0xff, 0x80, 0x01, 0) == 0xff8001);

	if (fb_direct) {
		fb = (UINT32*)pBurnDraw;
		fb_pitch = nBurnPitch >> 2;

		for (INT32 y = 0; y < nScreenHeight; y++)
			memset (pBurnDraw + y * nBurnPitch, 0, nScreenWidth * sizeof(UINT32));
	} else {
		fb = pBitmap;
		fb_pitch = nScreenWidth;
	}

	for (INT32 i = 0; i < vector_cnt && i < TABLE_SIZE; i++, ptr++)
	{
		if (ptr->color == -1) break;

		INT32 curr_y = ptr->y * vector_scaleY;
		INT32 curr_x = ptr->x * vector_scaleX;

		if (ptr->intensity != 0) { // intensity 0 means turn off the beam...
			const UINT32 *pal = &pPalette[ptr->color * 256];

			if (vector_antialias) {
				line_aa(curr_x, curr_y, prev_x, prev_y, pal, ptr->intensity);
			} else {
				line_plain(curr_x, curr_y, prev_x, prev_y, pal[ptr->intensity]);
			}
		}

		prev_x = curr_x;
		prev_y = curr_y;
	}

	if (fb_direct) return; // already on the screen

	// copy the dirty chunks to the screen (clearing pBitmap behind us), only draw pixels that aren't black
	const INT32 cx0 = (clip_xmin < 0) ? 0 : clip_xmin;
	const INT32 cx1 = (clip_xmax > nScreenWidth - 1) ? nScreenWidth - 1 : clip_xmax;

	for (INT32 y = 0; y < nScreenHeight; y++)
	{
		UINT8 *dst = pBurnDraw + y * nBurnPitch;
		UINT32 *src = &pBitmap[y * nScreenWidth];
		UINT32 *m = dirty_mask + y * dirty_words;
		const INT32 visible = (y >= clip_ymin && y <= clip_ymax);

		memset (dst, 0, nScreenWidth * nBurnBpp);

		for (INT32 w = 0; w < dirty_words; w++)
		{
			UINT32 bits = m[w];
			m[w] = 0;

			while (bits) {
				INT32 b = 0;
				while (!(bits & (1u << b))) b++;
				bits &= ~(1u << b);

				const INT32 xs = ((w << 5) + b) << 5;
				const INT32 xe = (xs + 31 > nScreenWidth - 1) ? nScreenWidth - 1 : xs + 31;

				if (visible) {
					INT32 a = (xs < cx0) ? cx0 : xs;
					INT32 e = (xe > cx1) ? cx1 : xe;
					for (INT32 x = a; x <= e; x++) {
						UINT32 p = src[x];
						if (p) {
							p = pix_cb(x, y, p);
							PutPix(dst + x * nBurnBpp, BurnHighCol((p >> 16) & 0xff, (p >> 8) & 0xff, p & 0xff, 0));
						}
					}
				}

				memset (src + xs, 0, (xe - xs + 1) * sizeof(UINT32));
			}
		}
	}
}

void vector_reset()
{
	vector_cnt = 0;
	vector_ptr = &vector_table[0];
	vector_ptr->color = -1;
}

void vector_init()
{
	GenericTilesInit();

	BurnResizeCallback = vector_resize_callback;

	vector_set_clip(0, nScreenWidth, 0, nScreenHeight);

	alloc_bitmap();

	vector_table = (struct vector_line*)BurnMalloc(TABLE_SIZE * sizeof(vector_line));

	memset (vector_table, 0, TABLE_SIZE * sizeof(vector_line));

	vector_set_scale(-1, -1); // default 1x
	vector_set_offsets(0, 0);
	vector_set_gamma(vector_gamma_corr);

	for (INT32 i = 0; i < 766; i++) {
		sat_scale[i] = (i > 0xff) ? ((0xff << 8) / i) : 0x100;
	}

	vector_set_pix_cb(dummy_pix_cb);

	vector_reset();
}

void vector_exit()
{
	GenericTilesExit();

	BurnFree(pBitmap);
	BurnFree(dirty_mask);

	pPalette = NULL;

	BurnFree (vector_table);
	vector_ptr = NULL;
}

INT32 vector_scan(INT32 nAction)
{
	if (nAction & ACB_VOLATILE) {
		ScanVar(vector_table, TABLE_SIZE * sizeof(vector_line), "Vector Table");

		SCAN_VAR(vector_cnt);
	}

	if (nAction & ACB_WRITE) {
		vector_ptr = &vector_table[vector_cnt];
	}

	return 0;
}
