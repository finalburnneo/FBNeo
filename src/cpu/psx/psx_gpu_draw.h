// FinalBurn Neo - Sony PlayStation GPU: drawing engine
// Included twice by psx_gpu.cpp, in namespaces psxgpu_w0 and psxgpu_w1, so
// that each drawing thread has its own command parser and drawing state.
// No include guard on purpose.

struct gpu_state {
	UINT32 status;
	UINT32 info;

	// command assembly
	UINT32 cmd[16];
	INT32  cmd_len;
	INT32  cmd_need;

	// polyline
	INT32  pl_active;
	INT32  pl_gouraud;
	INT32  pl_semi;
	INT32  pl_have_color;		// gouraud: next word is a colour
	UINT32 pl_color;
	UINT32 pl_last_color;
	INT32  pl_last_x, pl_last_y;

	// image transfers
	INT32  xfer_mode;			// 0 none, 1 cpu->vram, 2 vram->cpu
	INT32  xfer_x, xfer_y, xfer_w, xfer_h, xfer_cx, xfer_cy;

	// drawing environment
	INT32  tx, ty;				// texture page base
	INT32  abr, tp;
	INT32  ti;					// interleaved 4 / 8 bit textures (type 1 only)
	INT32  dither;
	INT32  draw_display;
	INT32  ix, iy;				// rectangle flips (type 2)
	INT32  twmx, twmy, twox, twoy; // texture window (in 8 pixel units)
	INT32  clip_x1, clip_y1, clip_x2, clip_y2;
	INT32  off_x, off_y;
	INT32  set_mask, check_mask;

	// display
	INT32  disp_x, disp_y;
	INT32  hstart, hend, vstart, vend;
};

static gpu_state gpu;

// VRAM rows this engine leaves to the other drawing thread: bit 0 even rows,
// bit 1 odd rows (0: draws everything, 3: draws nothing)
static INT32 skip_rows = 0;
#define ROW_SKIPPED(y)	((skip_rows >> ((y) & 1)) & 1)

static const INT32 dither_table[4][4] = {
	{ -4,  0, -3,  1 },
	{  2, -2,  3, -1 },
	{ -3,  1, -4,  0 },
	{  3, -1,  2, -2 }
};

static inline UINT16 *VRAM(INT32 x, INT32 y)
{
	return &vram[((y & vram_ymask) << 10) | (x & 1023)];
}

static inline INT32 sext11(UINT32 v)
{
	return ((INT32)(v << 21)) >> 21;
}

// ---------------------------------------------------------------------------
// pixel pipeline

static inline UINT16 blend(UINT16 back, UINT16 front, INT32 abr)
{
	INT32 br = back & 0x1f, bg = (back >> 5) & 0x1f, bb = (back >> 10) & 0x1f;
	INT32 fr = front & 0x1f, fg = (front >> 5) & 0x1f, fb = (front >> 10) & 0x1f;
	INT32 r, g, b;

	switch (abr) {
		case 0: r = (br + fr) >> 1; g = (bg + fg) >> 1; b = (bb + fb) >> 1; break;
		case 1: r = br + fr; g = bg + fg; b = bb + fb; break;
		case 2: r = br - fr; g = bg - fg; b = bb - fb; break;
		default: r = br + (fr >> 2); g = bg + (fg >> 2); b = bb + (fb >> 2); break;
	}

	if (r < 0) r = 0; else if (r > 31) r = 31;
	if (g < 0) g = 0; else if (g > 31) g = 31;
	if (b < 0) b = 0; else if (b > 31) b = 31;

	return r | (g << 5) | (b << 10);
}

// final write: col is bgr555 (bit 15 = "semi-transparent / mask" source bit)
static inline void plot(INT32 x, INT32 y, UINT16 col, INT32 semi, INT32 abr)
{
	UINT16 *p = VRAM(x, y);
	if (gpu.check_mask && (*p & 0x8000)) return;

	UINT16 out = col & 0x7fff;
	if (semi) out = blend(*p, out, abr);

	*p = out | (col & 0x8000) | (gpu.set_mask ? 0x8000 : 0);
}

// 8 bit per channel colour -> 555 with optional dithering
static inline UINT16 rgb_to_555(INT32 r, INT32 g, INT32 b, INT32 x, INT32 y, INT32 dither)
{
	if (dither) {
		INT32 d = dither_table[y & 3][x & 3];
		r += d; g += d; b += d;
		if (r < 0) r = 0; else if (r > 255) r = 255;
		if (g < 0) g = 0; else if (g > 255) g = 255;
		if (b < 0) b = 0; else if (b > 255) b = 255;
	}
	return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10);
}

struct tex_env {
	INT32 tx, ty, tp;
	INT32 clut_x, clut_y;
	INT32 r, g, b, dither;	// flat colour for modulation (filled in by get_span_tex_fn)
	UINT8 mr[32], mg[32], mb[32];	// direct modulation: shade_mul[level][colour] per channel
	INT32 modulate;					// SIMD path: 0 = texel as is, 1 = modulate by r / g / b
	INT32 semi;						// SIMD path: semi transparency (blend mode passed per span)
};

// SSE2 span shading (x86 / x64 hosts with SSE2); the scalar code stays for the rest

#ifdef PSX_GPU_SIMD
template <INT32 TP> static void draw_span_tex_simd(INT32 y, INT32 xs, INT32 xe, INT64 u, INT64 v, INT64 dudx, INT64 dvdx, INT32 abr, const tex_env *te);
#endif

// ---------------------------------------------------------------------------
// triangles

struct vertex {
	INT32 x, y;
	INT32 r, g, b;
	INT32 u, v;
};

// 32 bit accumulators when the whole span stays in range (cheaper on 32 bit hosts)
static inline INT32 fits32(INT64 a, INT64 d, INT32 n)
{
	const INT64 lim = 0x3fffffff;
	INT64 e = a + d * n;
	return a > -lim && a < lim && e > -lim && e < lim;
}

// fixed shading tables (built once):
// shade_mul[t][c] = min(255, (t << 3) * c >> 7)      texel channel (5 bit) x colour (8 bit)
// shade_q[i][v]   = clamp(v + dither, 0, 255) >> 3    i = dither row * 4 + column, 16 = no dither
static UINT8 shade_mul[32][256];
static UINT8 shade_q[17][256];
static INT32 shade_ready = 0;

static void build_shade_tables()
{
	for (INT32 t = 0; t < 32; t++)
		for (INT32 c = 0; c < 256; c++) {
			INT32 m = (t << 3) * c >> 7;
			shade_mul[t][c] = (m > 255) ? 255 : m;
		}
	for (INT32 i = 0; i < 17; i++)
		for (INT32 v = 0; v < 256; v++) {
			INT32 o = v + ((i < 16) ? dither_table[i >> 2][i & 3] : 0);
			if (o < 0) o = 0; else if (o > 255) o = 255;
			shade_q[i][v] = o >> 3;
		}

	shade_ready = 1;
}

// texture modulation tables for flat shaded primitives:
// [dither row * 4 + column][channel * 32 + 5 bit texel channel] -> output channel in place.
// Cached by colour and dither enable, as most primitives share one colour.
static UINT16 mod_lut[16][96];
static INT32 mod_key = -1;

static void build_mod_lut(INT32 cr, INT32 cg, INT32 cb, INT32 dither)
{
	INT32 key = cr | (cg << 8) | (cb << 16) | (dither << 24);
	if (key == mod_key) return;
	mod_key = key;

	const INT32 col[3] = { cr, cg, cb };
	for (INT32 c = 0; c < 3; c++) {
		for (INT32 t = 0; t < 32; t++) {
			INT32 m = (t << 3) * col[c] >> 7;
			if (m > 255) m = 255;
			for (INT32 i = 0; i < 16; i++) {
				INT32 v = m + (dither ? dither_table[i >> 2][i & 3] : 0);
				if (v < 0) v = 0; else if (v > 255) v = 255;
				mod_lut[i][c * 32 + t] = (v >> 3) << (c * 5);
			}
		}
	}
}

// flat shaded textured span (the common case: sprites and backgrounds)
// MOD: 0 = texel as is, 1 = modulate through mod_lut, 2 = modulate by direct maths
template <typename ACC, INT32 TP, INT32 VCONST, INT32 MOD, INT32 SEMI>
static void draw_span_tex_acc(INT32 y, INT32 xs, INT32 xe, ACC u, ACC v, ACC dudx, ACC dvdx, INT32 abr, const tex_env *te)
{
	const INT32 dither = te->dither;
	UINT16 *line = &vram[(y & vram_ymask) << 10];
	const INT32 check = gpu.check_mask;
	const UINT16 setm = gpu.set_mask ? 0x8000 : 0;
	const INT32 umask = ~(gpu.twmx << 3) & 0xff, uoff = (gpu.twox & gpu.twmx) << 3;
	const INT32 vmask = ~(gpu.twmy << 3) & 0xff, voff = (gpu.twoy & gpu.twmy) << 3;
	const INT32 tx = te->tx, ty = te->ty, ymask = vram_ymask, clutx = te->clut_x;
	const UINT16 *clut = &vram[(te->clut_y & ymask) << 10];
	const UINT16 *lut = mod_lut[(y & 3) << 2];
	const UINT16 *vr = vram;

	const UINT16 *trow = &vr[((ty + ((((INT32)(v >> 16)) & vmask) | voff)) & ymask) << 10];
	// 4 bit: tx <= 960 with u >> 2 <= 63, and clut x <= 1008 with index <= 15, so nothing wraps
	const UINT16 *trow4 = trow + tx, *clut4 = clut + clutx;
	// direct modulation: dither row tables (column picked per pixel) and the per channel levels
	const UINT8 *qrow = shade_q[dither ? ((y & 3) << 2) : 16];
	const INT32 qmask = dither ? 3 : 0;
	const UINT8 *mr = te->mr, *mg = te->mg, *mb = te->mb;

	for (INT32 x = xs; x <= xe; x++)
	{
		INT32 tu = ((INT32)(u >> 16) & umask) | uoff;
		u += dudx;
		if (!VCONST) {
			trow = &vr[((ty + ((((INT32)(v >> 16)) & vmask) | voff)) & ymask) << 10];
			trow4 = trow + tx;
			v += dvdx;
		}

		UINT16 t;
		if (TP == 0)      t = clut4[(trow4[tu >> 2] >> ((tu & 3) << 2)) & 0x0f];
		else if (TP == 1) t = clut[(clutx + ((trow[(tx + (tu >> 1)) & 1023] >> ((tu & 1) << 3)) & 0xff)) & 1023];
		else              t = trow[(tx + tu) & 1023];

		if (t == 0) continue;

		UINT16 col = t;
		if (MOD == 1) {
			const UINT16 *l = lut + (x & 3) * 96;
			col = l[t & 0x1f] | l[32 + ((t >> 5) & 0x1f)] | l[64 + ((t >> 10) & 0x1f)] | (t & 0x8000);
		} else if (MOD == 2) {
			const UINT8 *q = qrow + ((x & qmask) << 8);	// shade_q rows are 256 apart
			col = q[mr[t & 0x1f]] | (q[mg[(t >> 5) & 0x1f]] << 5) | (q[mb[(t >> 10) & 0x1f]] << 10) | (t & 0x8000);
		}

		UINT16 *p = &line[x];
		if (check && (*p & 0x8000)) continue;

		UINT16 out = col & 0x7fff;
		if (SEMI && (t & 0x8000)) out = blend(*p, out, abr);
		*p = out | (col & 0x8000) | setm;
	}
}


template <INT32 TP, INT32 VCONST, INT32 MOD, INT32 SEMI>
static void draw_span_tex(INT32 y, INT32 xs, INT32 xe, INT64 u, INT64 v, INT64 dudx, INT64 dvdx, INT32 abr, const tex_env *te)
{
	INT32 n = xe - xs + 1;
	if (fits32(u, dudx, n) && fits32(v, dvdx, n))
		draw_span_tex_acc<INT32, TP, VCONST, MOD, SEMI>(y, xs, xe, (INT32)u, (INT32)v, (INT32)dudx, (INT32)dvdx, abr, te);
	else
		draw_span_tex_acc<INT64, TP, VCONST, MOD, SEMI>(y, xs, xe, u, v, dudx, dvdx, abr, te);
}

typedef void (*span_tex_fn)(INT32, INT32, INT32, INT64, INT64, INT64, INT64, INT32, const tex_env *);

#define SPAN_TEX_V(tp, vc) \
	draw_span_tex<tp, vc, 0, 0>, draw_span_tex<tp, vc, 0, 1>, draw_span_tex<tp, vc, 1, 0>, \
	draw_span_tex<tp, vc, 1, 1>, draw_span_tex<tp, vc, 2, 0>, draw_span_tex<tp, vc, 2, 1>
#define SPAN_TEX_SET(tp) { SPAN_TEX_V(tp, 0), SPAN_TEX_V(tp, 1) }

static const span_tex_fn span_tex_table[3][12] = { SPAN_TEX_SET(0), SPAN_TEX_SET(1), SPAN_TEX_SET(2) };
#undef SPAN_TEX_SET
#undef SPAN_TEX_V

// pick the flat textured span routine and fill in te's modulation colour.
// Modulated primitives use the lookup table when it already holds their
// colour or they are big enough to pay for rebuilding it; small lit polygons
// (3D models) use direct maths instead.
static span_tex_fn get_span_tex_fn(INT32 tp, INT32 vconst, INT32 raw, INT32 dither, INT32 semi,
	INT32 r, INT32 g, INT32 b, INT64 pixels, tex_env *te)
{
#ifdef PSX_GPU_SIMD
	// fetch the span's texels, then shade (and blend) 8 pixels at a time
	{
		te->r = r; te->g = g; te->b = b; te->dither = dither;
		te->semi = semi;
		te->modulate = !raw && (dither || r != 0x80 || g != 0x80 || b != 0x80);
		switch (tp) {
			case 0:  return draw_span_tex_simd<0>;
			case 1:  return draw_span_tex_simd<1>;
			default: return draw_span_tex_simd<2>;
		}
	}
#endif
	INT32 mod = 0;
	if (!raw && (dither || r != 0x80 || g != 0x80 || b != 0x80)) {
		INT32 key = r | (g << 8) | (b << 16) | (dither << 24);
		if (key == mod_key || pixels >= 2048) {
			build_mod_lut(r, g, b, dither);
			mod = 1;
		} else {
			mod = 2;
		}
	}
	te->r = r; te->g = g; te->b = b; te->dither = dither;
	if (mod == 2) {
		// one column of shade_mul per channel for this primitive's colour
		for (INT32 i = 0; i < 32; i++) {
			te->mr[i] = shade_mul[i][r];
			te->mg[i] = shade_mul[i][g];
			te->mb[i] = shade_mul[i][b];
		}
	}
	if (tp > 2) tp = 2;
	return span_tex_table[tp][vconst * 6 + mod * 2 + (semi ? 1 : 0)];
}

// one horizontal span of a triangle. Attributes are 16.16 fixed point values
// already offset by 0x8000 for rounding, stepped once per pixel.

// flat shaded, untextured span (fills, fades, shadows). ABR 0-3 = blend mode, 4 = opaque.
// col4 holds the colour for each dither column (all the same without dithering).
template <INT32 ABR>
static void draw_span_flat_abr(INT32 y, INT32 xs, INT32 xe, const UINT16 *col4)
{
	UINT16 *line = &vram[(y & vram_ymask) << 10];
	const INT32 check = gpu.check_mask;
	const UINT16 setm = gpu.set_mask ? 0x8000 : 0;

	for (INT32 x = xs; x <= xe; x++)
	{
		UINT16 *p = &line[x];
		if (check && (*p & 0x8000)) continue;

		UINT16 f = col4[x & 3];
		if (ABR == 4) {
			*p = f | setm;
		} else {
			*p = blend(*p, f, ABR) | setm;
		}
	}
}

static void draw_span_flat(INT32 y, INT32 xs, INT32 xe, INT32 r, INT32 g, INT32 b, INT32 semi, INT32 abr, INT32 dither)
{
	UINT16 col4[4];
	for (INT32 i = 0; i < 4; i++) col4[i] = rgb_to_555(r, g, b, i, y, dither);

	switch (semi ? abr : 4) {
		case 0: draw_span_flat_abr<0>(y, xs, xe, col4); break;
		case 1: draw_span_flat_abr<1>(y, xs, xe, col4); break;
		case 2: draw_span_flat_abr<2>(y, xs, xe, col4); break;
		case 3: draw_span_flat_abr<3>(y, xs, xe, col4); break;
		default: draw_span_flat_abr<4>(y, xs, xe, col4); break;
	}
}

// gouraud shaded textured span, in two passes (texel fetch, then shading) so
// each loop keeps few enough values live to stay in registers
template <typename ACC, INT32 TP, INT32 WIN, INT32 VCONST>
static void fetch_texels_x(UINT16 *out, INT32 n, ACC u, ACC v, ACC dudx, ACC dvdx, const tex_env *te)
{
	const INT32 umask = WIN ? (~(gpu.twmx << 3) & 0xff) : 0xff, uoff = WIN ? ((gpu.twox & gpu.twmx) << 3) : 0;
	const INT32 vmask = WIN ? (~(gpu.twmy << 3) & 0xff) : 0xff, voff = WIN ? ((gpu.twoy & gpu.twmy) << 3) : 0;
	const INT32 tx = te->tx, ty = te->ty, ymask = vram_ymask, clutx = te->clut_x;
	const UINT16 *clut = &vram[(te->clut_y & ymask) << 10];
	// 4 bit: tx <= 960 with u >> 2 <= 63, and clut x <= 1008 with index <= 15, so nothing wraps
	const UINT16 *clut4 = clut + clutx;
	const UINT16 *vr = vram;
	const UINT16 *trow = &vr[((ty + ((((INT32)(v >> 16)) & vmask) | voff)) & ymask) << 10];
	const UINT16 *trow4 = trow + tx;

	for (INT32 i = 0; i < n; i++)
	{
		INT32 tu = ((INT32)(u >> 16) & umask) | uoff;
		u += dudx;
		if (!VCONST) {
			trow = &vr[((ty + ((((INT32)(v >> 16)) & vmask) | voff)) & ymask) << 10];
			trow4 = trow + tx;
			v += dvdx;
		}

		if (TP == 0)      out[i] = clut4[(trow4[tu >> 2] >> ((tu & 3) << 2)) & 0x0f];
		else if (TP == 1) out[i] = clut[(clutx + ((trow[(tx + (tu >> 1)) & 1023] >> ((tu & 1) << 3)) & 0xff)) & 1023];
		else              out[i] = trow[(tx + tu) & 1023];
	}
}

// texels of a span into out[0 .. n): picks the variant for the texture window and v step
template <typename ACC, INT32 TP>
static void fetch_texels(UINT16 *out, INT32 n, ACC u, ACC v, ACC dudx, ACC dvdx, const tex_env *te)
{
	const INT32 win = (gpu.twmx | gpu.twmy) != 0;	// texture window masks in use
	if (dvdx == 0) {
		if (win) fetch_texels_x<ACC, TP, 1, 1>(out, n, u, v, dudx, dvdx, te);
		else     fetch_texels_x<ACC, TP, 0, 1>(out, n, u, v, dudx, dvdx, te);
	} else {
		if (win) fetch_texels_x<ACC, TP, 1, 0>(out, n, u, v, dudx, dvdx, te);
		else     fetch_texels_x<ACC, TP, 0, 0>(out, n, u, v, dudx, dvdx, te);
	}
}

template <typename ACC, INT32 CLAMP, INT32 RAW, INT32 SEMI, INT32 CHECK>
static void shade_texels(UINT16 *line, const UINT16 *tex, INT32 xs, INT32 xe, ACC r, ACC g, ACC b,
	ACC drdx, ACC dgdx, ACC dbdx, INT32 y, INT32 dither, INT32 abr)
{
	const UINT16 setm = gpu.set_mask ? 0x8000 : 0;
	// two small tables (12KB, stays in L1) rather than one combined 139KB one
	const UINT8 (*q)[256] = &shade_q[dither ? ((y & 3) << 2) : 16];
	const INT32 qmask = dither ? 3 : 0;

	for (INT32 x = xs; x <= xe; x++, r += drdx, g += dgdx, b += dbdx)
	{
		UINT16 t = *tex++;
		if (t == 0) continue;

		UINT16 *p = &line[x];
		if (CHECK && (*p & 0x8000)) continue;

		UINT16 col = t;
		if (!RAW) {
			INT32 cr = (INT32)(r >> 16), cg = (INT32)(g >> 16), cb = (INT32)(b >> 16);
			if (CLAMP) {
				if (cr < 0) cr = 0; else if (cr > 255) cr = 255;
				if (cg < 0) cg = 0; else if (cg > 255) cg = 255;
				if (cb < 0) cb = 0; else if (cb > 255) cb = 255;
			}
			const UINT8 *qq = q[x & qmask];
			col = qq[shade_mul[t & 0x1f][cr]] | (qq[shade_mul[(t >> 5) & 0x1f][cg]] << 5) |
				(qq[shade_mul[(t >> 10) & 0x1f][cb]] << 10) | (t & 0x8000);
		}

		UINT16 out = col & 0x7fff;
		if (SEMI && (t & 0x8000)) out = blend(*p, out, abr);
		*p = out | (col & 0x8000) | setm;
	}
}

template <typename ACC, INT32 CLAMP>
static void shade_texels_any(UINT16 *line, const UINT16 *tex, INT32 xs, INT32 xe, ACC r, ACC g, ACC b,
	ACC drdx, ACC dgdx, ACC dbdx, INT32 y, INT32 raw, INT32 semi, INT32 dither, INT32 abr)
{
	const INT32 sel = (raw ? 4 : 0) | (semi ? 2 : 0) | (gpu.check_mask ? 1 : 0);
	switch (sel) {
		case 0: shade_texels<ACC, CLAMP, 0, 0, 0>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
		case 1: shade_texels<ACC, CLAMP, 0, 0, 1>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
		case 2: shade_texels<ACC, CLAMP, 0, 1, 0>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
		case 3: shade_texels<ACC, CLAMP, 0, 1, 1>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
		case 4: shade_texels<ACC, CLAMP, 1, 0, 0>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
		case 5: shade_texels<ACC, CLAMP, 1, 0, 1>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
		case 6: shade_texels<ACC, CLAMP, 1, 1, 0>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
		default: shade_texels<ACC, CLAMP, 1, 1, 1>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, dither, abr); break;
	}
}

#ifdef PSX_GPU_SIMD
// dither offsets for 8 consecutive pixels: [row][x & 3 of the first pixel][lane]
static INT16 simd_dither[4][4][8];

static void simd_init()
{
	for (INT32 r = 0; r < 4; r++)
		for (INT32 ph = 0; ph < 4; ph++)
			for (INT32 k = 0; k < 8; k++)
				simd_dither[r][ph][k] = dither_table[r][(ph + k) & 3];
}

// texture modulation for 8 texels t with colour levels c* (0..255) and dither d,
// exactly the scalar shade_mul / shade_q arithmetic: every intermediate fits 16 bits
static inline __m128i simd_modulate(__m128i t, __m128i cr, __m128i cg, __m128i cb, __m128i d)
{
	const __m128i m31 = _mm_set1_epi16(31), c255 = _mm_set1_epi16(255), zero = _mm_setzero_si128();

	__m128i r = _mm_slli_epi16(_mm_and_si128(t, m31), 3);
	__m128i g = _mm_slli_epi16(_mm_and_si128(_mm_srli_epi16(t, 5), m31), 3);
	__m128i b = _mm_slli_epi16(_mm_and_si128(_mm_srli_epi16(t, 10), m31), 3);

	// (level << 3) * colour <= 248 * 255 = 63240: the low 16 bits hold the whole product
	r = _mm_min_epi16(_mm_srli_epi16(_mm_mullo_epi16(r, cr), 7), c255);
	g = _mm_min_epi16(_mm_srli_epi16(_mm_mullo_epi16(g, cg), 7), c255);
	b = _mm_min_epi16(_mm_srli_epi16(_mm_mullo_epi16(b, cb), 7), c255);

	r = _mm_srli_epi16(_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(r, d), zero), c255), 3);
	g = _mm_srli_epi16(_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(g, d), zero), c255), 3);
	b = _mm_srli_epi16(_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(b, d), zero), c255), 3);

	return _mm_or_si128(_mm_or_si128(r, _mm_slli_epi16(g, 5)),
		_mm_or_si128(_mm_slli_epi16(b, 10), _mm_and_si128(t, _mm_set1_epi16((short)0x8000))));
}

// write 8 pixels: texel 0 is transparent, and with mask checking set pixels stay
static inline void simd_store(UINT16 *p, __m128i col, __m128i t, __m128i setm, INT32 check)
{
	const __m128i zero = _mm_setzero_si128();
	__m128i dst = _mm_loadu_si128((const __m128i *)p);
	__m128i keep = _mm_cmpeq_epi16(t, zero);
	if (check) keep = _mm_or_si128(keep, _mm_srai_epi16(dst, 15));
	col = _mm_or_si128(col, setm);
	_mm_storeu_si128((__m128i *)p, _mm_or_si128(_mm_and_si128(keep, dst), _mm_andnot_si128(keep, col)));
}

// one pixel the scalar way (span tails)
static inline void simd_tail_pixel(UINT16 *p, UINT16 t, INT32 x, INT32 y, INT32 cr, INT32 cg, INT32 cb,
	INT32 modulate, INT32 dither, UINT16 setm, INT32 check)
{
	if (t == 0) return;
	if (check && (*p & 0x8000)) return;
	UINT16 col = t;
	if (modulate) {
		const UINT8 *q = shade_q[dither ? (((y & 3) << 2) | (x & 3)) : 16];
		col = q[shade_mul[t & 0x1f][cr]] | (q[shade_mul[(t >> 5) & 0x1f][cg]] << 5) |
			(q[shade_mul[(t >> 10) & 0x1f][cb]] << 10) | (t & 0x8000);
	}
	*p = col | setm;
}

// PSX semi transparency on 8 xBGR555 pixels (bit 15 ignored), as blend():
// 0: (B + F) / 2, 1: B + F, 2: B - F, 3: B + F / 4, saturated per channel
template <INT32 ABR>
static inline __m128i simd_blend(__m128i back, __m128i front)
{
	const __m128i m31 = _mm_set1_epi16(31), zero = _mm_setzero_si128();
	__m128i out = zero;
	for (INT32 sh = 0; sh <= 10; sh += 5) {
		__m128i bc = _mm_and_si128(_mm_srli_epi16(back, sh), m31);
		__m128i fc = _mm_and_si128(_mm_srli_epi16(front, sh), m31);
		__m128i c;
		if (ABR == 0) c = _mm_srli_epi16(_mm_add_epi16(bc, fc), 1);
		else if (ABR == 1) c = _mm_min_epi16(_mm_add_epi16(bc, fc), m31);
		else if (ABR == 2) c = _mm_max_epi16(_mm_sub_epi16(bc, fc), zero);
		else c = _mm_min_epi16(_mm_add_epi16(bc, _mm_srli_epi16(fc, 2)), m31);
		out = _mm_or_si128(out, _mm_slli_epi16(c, sh));
	}
	return out;
}

// textured span with semi transparency: texels with bit 15 set are blended
template <INT32 ABR>
static void simd_store_semi(UINT16 *p, __m128i col, __m128i t, __m128i setm, INT32 check)
{
	const __m128i zero = _mm_setzero_si128(), m7fff = _mm_set1_epi16(0x7fff), m8000 = _mm_set1_epi16((short)0x8000);
	__m128i dst = _mm_loadu_si128((const __m128i *)p);
	__m128i keep = _mm_cmpeq_epi16(t, zero);
	if (check) keep = _mm_or_si128(keep, _mm_srai_epi16(dst, 15));
	__m128i semi = _mm_srai_epi16(t, 15);										// lanes to blend
	__m128i front = _mm_and_si128(col, m7fff);
	__m128i out = _mm_or_si128(_mm_and_si128(semi, simd_blend<ABR>(dst, front)), _mm_andnot_si128(semi, front));
	out = _mm_or_si128(_mm_or_si128(out, _mm_and_si128(col, m8000)), setm);
	_mm_storeu_si128((__m128i *)p, _mm_or_si128(_mm_and_si128(keep, dst), _mm_andnot_si128(keep, out)));
}

template <INT32 TP, INT32 ABR>
static void draw_span_tex_simd_semi(INT32 y, INT32 xs, INT32 n, const UINT16 *tex, const tex_env *te)
{
	UINT16 *line = &vram[(y & vram_ymask) << 10] + xs;
	const INT32 check = gpu.check_mask;
	const UINT16 setm16 = gpu.set_mask ? 0x8000 : 0;
	const __m128i setm = _mm_set1_epi16((short)setm16);
	const INT32 modulate = te->modulate, dither = te->dither;
	const __m128i cr = _mm_set1_epi16(te->r), cg = _mm_set1_epi16(te->g), cb = _mm_set1_epi16(te->b);
	const __m128i d = dither ? _mm_loadu_si128((const __m128i *)simd_dither[y & 3][xs & 3]) : _mm_setzero_si128();

	INT32 i = 0;
	for (; i + 8 <= n; i += 8) {
		__m128i t = _mm_loadu_si128((const __m128i *)(tex + i));
		__m128i col = modulate ? simd_modulate(t, cr, cg, cb, d) : t;
		simd_store_semi<ABR>(line + i, col, t, setm, check);
	}
	for (; i < n; i++) {
		UINT16 *p = line + i, t = tex[i];
		if (t == 0) continue;
		if (check && (*p & 0x8000)) continue;
		UINT16 col = t;
		if (modulate) {
			const UINT8 *q = shade_q[dither ? (((y & 3) << 2) | ((xs + i) & 3)) : 16];
			col = q[shade_mul[t & 0x1f][te->r]] | (q[shade_mul[(t >> 5) & 0x1f][te->g]] << 5) |
				(q[shade_mul[(t >> 10) & 0x1f][te->b]] << 10) | (t & 0x8000);
		}
		UINT16 out = col & 0x7fff;
		if (t & 0x8000) out = blend(*p, out, ABR);
		*p = out | (col & 0x8000) | setm16;
	}
}

// Does drawing row y, x in [xs, xe] write texels or palette entries this span
// reads? Then texels must be fetched pixel by pixel as they are drawn, like the
// scalar path does, so both give the same picture.
template <INT32 TP>
static INT32 span_overlaps_texture(INT32 y, INT32 xs, INT32 xe, const tex_env *te)
{
	const INT32 ymask = vram_ymask;
	const INT32 w = (TP == 0) ? 64 : (TP == 1) ? 128 : 256;	// VRAM words a texture page row spans

	if (((y - te->ty) & ymask) < 256) {
		INT32 a0 = te->tx, a1 = te->tx + w - 1;					// may run past 1023 and wrap
		if (xe >= a0 && xs <= a1) return 1;
		if (a1 > 1023 && xs <= a1 - 1024) return 1;
	}
	if (TP < 2 && ((y - te->clut_y) & ymask) == 0) {
		INT32 c0 = te->clut_x, c1 = te->clut_x + ((TP == 0) ? 16 : 256) - 1;
		if (xe >= c0 && xs <= c1) return 1;
		if (c1 > 1023 && xs <= c1 - 1024) return 1;
	}
	return 0;
}

// fetch-as-you-draw version of draw_span_tex_simd for spans that overlap their texture
template <INT32 TP>
static void draw_span_tex_overlap(INT32 y, INT32 xs, INT32 xe, INT64 u, INT64 v, INT64 dudx, INT64 dvdx, INT32 abr, const tex_env *te)
{
	const INT32 umask = ~(gpu.twmx << 3) & 0xff, uoff = (gpu.twox & gpu.twmx) << 3;
	const INT32 vmask = ~(gpu.twmy << 3) & 0xff, voff = (gpu.twoy & gpu.twmy) << 3;
	const INT32 ymask = vram_ymask, check = gpu.check_mask;
	const UINT16 setm = gpu.set_mask ? 0x8000 : 0;
	UINT16 *line = &vram[(y & ymask) << 10];
	const UINT16 *clut = &vram[(te->clut_y & ymask) << 10];

	for (INT32 x = xs; x <= xe; x++, u += dudx, v += dvdx)
	{
		INT32 tu = ((INT32)(u >> 16) & umask) | uoff;
		INT32 tv = ((INT32)(v >> 16) & vmask) | voff;
		const UINT16 *trow = &vram[((te->ty + tv) & ymask) << 10];
		UINT16 t;
		if (TP == 0)      t = clut[(te->clut_x + ((trow[(te->tx + (tu >> 2)) & 1023] >> ((tu & 3) << 2)) & 0x0f)) & 1023];
		else if (TP == 1) t = clut[(te->clut_x + ((trow[(te->tx + (tu >> 1)) & 1023] >> ((tu & 1) << 3)) & 0xff)) & 1023];
		else              t = trow[(te->tx + tu) & 1023];

		if (t == 0) continue;
		UINT16 *p = &line[x];
		if (check && (*p & 0x8000)) continue;

		UINT16 col = t;
		if (te->modulate) {
			const UINT8 *q = shade_q[te->dither ? (((y & 3) << 2) | (x & 3)) : 16];
			col = q[shade_mul[t & 0x1f][te->r]] | (q[shade_mul[(t >> 5) & 0x1f][te->g]] << 5) |
				(q[shade_mul[(t >> 10) & 0x1f][te->b]] << 10) | (t & 0x8000);
		}
		UINT16 out = col & 0x7fff;
		if (te->semi && (t & 0x8000)) out = blend(*p, out, abr);
		*p = out | (col & 0x8000) | setm;
	}
}

// flat (or no) modulation, opaque
template <INT32 TP>
static void draw_span_tex_simd(INT32 y, INT32 xs, INT32 xe, INT64 u, INT64 v, INT64 dudx, INT64 dvdx, INT32 abr, const tex_env *te)
{
	UINT16 tex[1024];
	INT32 n = xe - xs + 1;

	if (span_overlaps_texture<TP>(y, xs, xe, te)) {
		draw_span_tex_overlap<TP>(y, xs, xe, u, v, dudx, dvdx, abr, te);
		return;
	}

	if (fits32(u, dudx, n) && fits32(v, dvdx, n))
		fetch_texels<INT32, TP>(tex, n, (INT32)u, (INT32)v, (INT32)dudx, (INT32)dvdx, te);
	else
		fetch_texels<INT64, TP>(tex, n, u, v, dudx, dvdx, te);

	if (te->semi) {
		switch (abr) {
			case 0:  draw_span_tex_simd_semi<TP, 0>(y, xs, n, tex, te); break;
			case 1:  draw_span_tex_simd_semi<TP, 1>(y, xs, n, tex, te); break;
			case 2:  draw_span_tex_simd_semi<TP, 2>(y, xs, n, tex, te); break;
			default: draw_span_tex_simd_semi<TP, 3>(y, xs, n, tex, te); break;
		}
		return;
	}

	UINT16 *line = &vram[(y & vram_ymask) << 10] + xs;
	const INT32 check = gpu.check_mask;
	const UINT16 setm16 = gpu.set_mask ? 0x8000 : 0;
	const __m128i setm = _mm_set1_epi16((short)setm16);
	const INT32 modulate = te->modulate, dither = te->dither;
	const __m128i cr = _mm_set1_epi16(te->r), cg = _mm_set1_epi16(te->g), cb = _mm_set1_epi16(te->b);
	// steps of 8 pixels keep the same dither phase
	const __m128i d = dither ? _mm_loadu_si128((const __m128i *)simd_dither[y & 3][xs & 3]) : _mm_setzero_si128();

	INT32 i = 0;
	for (; i + 8 <= n; i += 8) {
		__m128i t = _mm_loadu_si128((const __m128i *)(tex + i));
		__m128i col = modulate ? simd_modulate(t, cr, cg, cb, d) : t;
		simd_store(line + i, col, t, setm, check);
	}
	for (; i < n; i++)
		simd_tail_pixel(line + i, tex[i], xs + i, y, te->r, te->g, te->b, modulate, dither, setm16, check);
}

// untextured gouraud span, opaque, colours within 0..255 and 32 bit accumulators
static void shade_gouraud_untex_simd(INT32 y, INT32 xs, INT32 xe, INT32 r, INT32 g, INT32 b,
	INT32 drdx, INT32 dgdx, INT32 dbdx, INT32 dither)
{
	UINT16 *line = &vram[(y & vram_ymask) << 10] + xs;
	INT32 n = xe - xs + 1;
	const INT32 check = gpu.check_mask;
	const UINT16 setm16 = gpu.set_mask ? 0x8000 : 0;
	const __m128i setm = _mm_set1_epi16((short)setm16), zero = _mm_setzero_si128(), c255 = _mm_set1_epi16(255);
	const __m128i d = dither ? _mm_loadu_si128((const __m128i *)simd_dither[y & 3][xs & 3]) : zero;

	__m128i r0 = _mm_set_epi32(r + 3 * drdx, r + 2 * drdx, r + drdx, r), r1 = _mm_add_epi32(r0, _mm_set1_epi32(4 * drdx));
	__m128i g0 = _mm_set_epi32(g + 3 * dgdx, g + 2 * dgdx, g + dgdx, g), g1 = _mm_add_epi32(g0, _mm_set1_epi32(4 * dgdx));
	__m128i b0 = _mm_set_epi32(b + 3 * dbdx, b + 2 * dbdx, b + dbdx, b), b1 = _mm_add_epi32(b0, _mm_set1_epi32(4 * dbdx));
	const __m128i sr = _mm_set1_epi32(8 * drdx), sg = _mm_set1_epi32(8 * dgdx), sb = _mm_set1_epi32(8 * dbdx);

	INT32 i = 0;
	for (; i + 8 <= n; i += 8) {
		__m128i cr = _mm_packs_epi32(_mm_srai_epi32(r0, 16), _mm_srai_epi32(r1, 16));
		__m128i cg = _mm_packs_epi32(_mm_srai_epi32(g0, 16), _mm_srai_epi32(g1, 16));
		__m128i cb = _mm_packs_epi32(_mm_srai_epi32(b0, 16), _mm_srai_epi32(b1, 16));
		cr = _mm_srli_epi16(_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(cr, d), zero), c255), 3);
		cg = _mm_srli_epi16(_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(cg, d), zero), c255), 3);
		cb = _mm_srli_epi16(_mm_min_epi16(_mm_max_epi16(_mm_add_epi16(cb, d), zero), c255), 3);
		__m128i col = _mm_or_si128(_mm_or_si128(cr, _mm_slli_epi16(cg, 5)), _mm_or_si128(_mm_slli_epi16(cb, 10), setm));

		UINT16 *p = line + i;
		if (check) {
			__m128i dst = _mm_loadu_si128((const __m128i *)p);
			__m128i keep = _mm_srai_epi16(dst, 15);
			col = _mm_or_si128(_mm_and_si128(keep, dst), _mm_andnot_si128(keep, col));
		}
		_mm_storeu_si128((__m128i *)p, col);

		r0 = _mm_add_epi32(r0, sr); r1 = _mm_add_epi32(r1, sr);
		g0 = _mm_add_epi32(g0, sg); g1 = _mm_add_epi32(g1, sg);
		b0 = _mm_add_epi32(b0, sb); b1 = _mm_add_epi32(b1, sb);
	}
	for (; i < n; i++) {
		UINT16 *p = line + i;
		if (check && (*p & 0x8000)) continue;
		const UINT8 *q = shade_q[dither ? (((y & 3) << 2) | ((xs + i) & 3)) : 16];
		INT32 rr = (r + i * drdx) >> 16, gg = (g + i * dgdx) >> 16, bb = (b + i * dbdx) >> 16;
		*p = q[rr] | (q[gg] << 5) | (q[bb] << 10) | setm16;
	}
}

// gouraud modulation, opaque; the caller has checked the colours stay within
// 0..255 and the 16.16 accumulators within 32 bits over the span
static void shade_texels_gouraud_simd(UINT16 *line, const UINT16 *tex, INT32 xs, INT32 xe,
	INT32 r, INT32 g, INT32 b, INT32 drdx, INT32 dgdx, INT32 dbdx, INT32 y, INT32 dither)
{
	INT32 n = xe - xs + 1;
	line += xs;
	const INT32 check = gpu.check_mask;
	const UINT16 setm16 = gpu.set_mask ? 0x8000 : 0;
	const __m128i setm = _mm_set1_epi16((short)setm16);
	const __m128i d = dither ? _mm_loadu_si128((const __m128i *)simd_dither[y & 3][xs & 3]) : _mm_setzero_si128();

	// lanes hold the accumulators of pixels i..i+3 and i+4..i+7
	__m128i r0 = _mm_set_epi32(r + 3 * drdx, r + 2 * drdx, r + drdx, r), r1 = _mm_add_epi32(r0, _mm_set1_epi32(4 * drdx));
	__m128i g0 = _mm_set_epi32(g + 3 * dgdx, g + 2 * dgdx, g + dgdx, g), g1 = _mm_add_epi32(g0, _mm_set1_epi32(4 * dgdx));
	__m128i b0 = _mm_set_epi32(b + 3 * dbdx, b + 2 * dbdx, b + dbdx, b), b1 = _mm_add_epi32(b0, _mm_set1_epi32(4 * dbdx));
	const __m128i sr = _mm_set1_epi32(8 * drdx), sg = _mm_set1_epi32(8 * dgdx), sb = _mm_set1_epi32(8 * dbdx);

	INT32 i = 0;
	for (; i + 8 <= n; i += 8) {
		__m128i t = _mm_loadu_si128((const __m128i *)(tex + i));
		__m128i cr = _mm_packs_epi32(_mm_srai_epi32(r0, 16), _mm_srai_epi32(r1, 16));
		__m128i cg = _mm_packs_epi32(_mm_srai_epi32(g0, 16), _mm_srai_epi32(g1, 16));
		__m128i cb = _mm_packs_epi32(_mm_srai_epi32(b0, 16), _mm_srai_epi32(b1, 16));
		simd_store(line + i, simd_modulate(t, cr, cg, cb, d), t, setm, check);
		r0 = _mm_add_epi32(r0, sr); r1 = _mm_add_epi32(r1, sr);
		g0 = _mm_add_epi32(g0, sg); g1 = _mm_add_epi32(g1, sg);
		b0 = _mm_add_epi32(b0, sb); b1 = _mm_add_epi32(b1, sb);
	}
	for (; i < n; i++) {
		INT32 rr = r + i * drdx, gg = g + i * dgdx, bb = b + i * dbdx;
		simd_tail_pixel(line + i, tex[i], xs + i, y, rr >> 16, gg >> 16, bb >> 16, 1, dither, setm16, check);
	}
}
#endif

template <INT32 TP>
static void draw_span_tex_gouraud(INT32 y, INT32 xs, INT32 xe, INT64 r, INT64 g, INT64 b, INT64 u, INT64 v,
	INT64 drdx, INT64 dgdx, INT64 dbdx, INT64 dudx, INT64 dvdx,
	INT32 raw, INT32 semi, INT32 dither, INT32 abr, const tex_env *te)
{
	UINT16 tex[1024];
	INT32 n = xe - xs + 1;

	if (fits32(u, dudx, n) && fits32(v, dvdx, n))
		fetch_texels<INT32, TP>(tex, n, (INT32)u, (INT32)v, (INT32)dudx, (INT32)dvdx, te);
	else
		fetch_texels<INT64, TP>(tex, n, u, v, dudx, dvdx, te);

	// colours interpolate linearly: if both ends are in range so is every pixel
	INT64 m = n - 1;
	INT64 ends[6] = { r >> 16, (r + drdx * m) >> 16, g >> 16, (g + dgdx * m) >> 16, b >> 16, (b + dbdx * m) >> 16 };
	INT32 clamp = 0;
	for (INT32 i = 0; i < 6; i++) if (ends[i] < 0 || ends[i] > 255) clamp = 1;

	UINT16 *line = &vram[(y & vram_ymask) << 10];

	if (!clamp && fits32(r, drdx, n) && fits32(g, dgdx, n) && fits32(b, dbdx, n)) {
#ifdef PSX_GPU_SIMD
		if (!raw && !semi) {
			shade_texels_gouraud_simd(line, tex, xs, xe, (INT32)r, (INT32)g, (INT32)b, (INT32)drdx, (INT32)dgdx, (INT32)dbdx, y, dither);
			return;
		}
#endif
		shade_texels_any<INT32, 0>(line, tex, xs, xe, (INT32)r, (INT32)g, (INT32)b, (INT32)drdx, (INT32)dgdx, (INT32)dbdx, y, raw, semi, dither, abr);
	}
	else
		shade_texels_any<INT64, 1>(line, tex, xs, xe, r, g, b, drdx, dgdx, dbdx, y, raw, semi, dither, abr);
}

template <INT32 TEXTURED, INT32 GOURAUD, INT32 TP>
static void draw_span(INT32 y, INT32 xs, INT32 xe, INT64 r, INT64 g, INT64 b, INT64 u, INT64 v,
	INT64 drdx, INT64 dgdx, INT64 dbdx, INT64 dudx, INT64 dvdx,
	INT32 fr, INT32 fg, INT32 fb, INT32 raw, INT32 semi, INT32 dither, INT32 abr, const tex_env *te)
{
	if (TEXTURED && GOURAUD && TP < 3) {
		draw_span_tex_gouraud<TP>(y, xs, xe, r, g, b, u, v, drdx, dgdx, dbdx, dudx, dvdx, raw, semi, dither, abr, te);
		return;
	}

	UINT16 *line = &vram[(y & vram_ymask) << 10];
	const INT32 check = gpu.check_mask;
	const UINT16 setm = gpu.set_mask ? 0x8000 : 0;

	// texture window: u' = (u & umask) | uoff
	const INT32 umask = ~(gpu.twmx << 3) & 0xff, uoff = (gpu.twox & gpu.twmx) << 3;
	const INT32 vmask = ~(gpu.twmy << 3) & 0xff, voff = (gpu.twoy & gpu.twmy) << 3;
	const UINT16 *clut = TEXTURED && TP != 2 ? &vram[((te->clut_y & vram_ymask) << 10)] : NULL;
	const INT32 clutx = te->clut_x, tx = te->tx, ty = te->ty, ymask = vram_ymask;
	const INT32 qbase = dither ? ((y & 3) << 2) : 16;
	const INT32 qstep = dither ? 1 : 0;

	// colours interpolate linearly, so if both ends of the span are in range
	// every pixel is and the per pixel clamp can be skipped
	INT32 cclamp = 0;
	if (GOURAUD) {
		INT64 n = xe - xs;
		INT64 ends[6] = { r >> 16, (r + drdx * n) >> 16, g >> 16, (g + dgdx * n) >> 16, b >> 16, (b + dbdx * n) >> 16 };
		for (INT32 i = 0; i < 6; i++) if (ends[i] < 0 || ends[i] > 255) cclamp = 1;
	}
#ifdef PSX_GPU_SIMD
	if (!TEXTURED && GOURAUD && !semi && !cclamp) {
		INT32 n = xe - xs + 1;
		if (fits32(r, drdx, n) && fits32(g, dgdx, n) && fits32(b, dbdx, n)) {
			shade_gouraud_untex_simd(y, xs, xe, (INT32)r, (INT32)g, (INT32)b, (INT32)drdx, (INT32)dgdx, (INT32)dbdx, dither);
			return;
		}
	}
#endif

	for (INT32 x = xs; x <= xe; x++)
	{
		INT32 cr = fr, cg = fg, cb = fb;
		if (GOURAUD) {
			cr = (INT32)(r >> 16); cg = (INT32)(g >> 16); cb = (INT32)(b >> 16);
			r += drdx; g += dgdx; b += dbdx;
			if (cclamp) {
				if (cr < 0) cr = 0; else if (cr > 255) cr = 255;
				if (cg < 0) cg = 0; else if (cg > 255) cg = 255;
				if (cb < 0) cb = 0; else if (cb > 255) cb = 255;
			}
		}
		const UINT8 *q = shade_q[qbase + (x & 3) * qstep];

		UINT16 col;
		INT32 blend_px = semi;

		if (TEXTURED) {
			INT32 tu = ((INT32)(u >> 16) & umask) | uoff;
			INT32 tv = ((INT32)(v >> 16) & vmask) | voff;
			u += dudx; v += dvdx;

			if (TP == 3) {			// interleaved 4 bit
				INT32 xi = ((tu >> 2) & ~0x3c) + ((tv << 2) & 0x3c);
				INT32 yi = (tv & ~0xf) + ((tu >> 4) & 0xf);
				tu = (xi << 2) | (tu & 3); tv = yi;
			} else if (TP == 4) {	// interleaved 8 bit
				INT32 xi = ((tu >> 1) & ~0x78) + ((tu << 2) & 0x40) + ((tv << 3) & 0x38);
				INT32 yi = (tv & ~0x7) + ((tu >> 5) & 0x7);
				tu = (xi << 1) | (tu & 1); tv = yi;
			}

			const UINT16 *trow = &vram[((ty + tv) & ymask) << 10];
			UINT16 t;
			if (TP == 0 || TP == 3) {
				INT32 idx = (trow[(tx + (tu >> 2)) & 1023] >> ((tu & 3) * 4)) & 0xf;
				t = clut[(clutx + idx) & 1023];
			} else if (TP == 1 || TP == 4) {
				INT32 idx = (trow[(tx + (tu >> 1)) & 1023] >> ((tu & 1) * 8)) & 0xff;
				t = clut[(clutx + idx) & 1023];
			} else {
				t = trow[(tx + tu) & 1023];
			}
			if (t == 0) continue;

			blend_px = semi && (t & 0x8000);

			if (raw) {
				col = t;
			} else {
				col = q[shade_mul[t & 0x1f][cr]] | (q[shade_mul[(t >> 5) & 0x1f][cg]] << 5) |
					(q[shade_mul[(t >> 10) & 0x1f][cb]] << 10) | (t & 0x8000);
			}
		} else {
			col = q[cr] | (q[cg] << 5) | (q[cb] << 10);
		}

		UINT16 *p = &line[x];
		if (check && (*p & 0x8000)) continue;

		UINT16 out = col & 0x7fff;
		if (blend_px) out = blend(*p, out, abr);
		*p = out | (col & 0x8000) | setm;
	}
}

typedef void (*span_fn)(INT32, INT32, INT32, INT64, INT64, INT64, INT64, INT64, INT64, INT64, INT64, INT64, INT64,
	INT32, INT32, INT32, INT32, INT32, INT32, INT32, const tex_env *);

static span_fn get_span_fn(INT32 textured, INT32 gouraud, INT32 tp)
{
	if (!textured) return gouraud ? draw_span<0, 1, 0> : draw_span<0, 0, 0>;
	switch (tp) {
		case 3:  return gouraud ? draw_span<1, 1, 3> : draw_span<1, 0, 3>;	// interleaved 4 bit
		case 4:  return gouraud ? draw_span<1, 1, 4> : draw_span<1, 0, 4>;	// interleaved 8 bit
		case 0:  return gouraud ? draw_span<1, 1, 0> : draw_span<1, 0, 0>;
		case 1:  return gouraud ? draw_span<1, 1, 1> : draw_span<1, 0, 1>;
		default: return gouraud ? draw_span<1, 1, 2> : draw_span<1, 0, 2>;
	}
}

// n / d truncated toward zero like C's integer division (d > 0), via a double
// estimate: |n| < 2^53 so it is off by at most one, then fixed up exactly.
// Much cheaper than a 64 bit integer divide on most x86 CPUs.
static inline INT64 div_trunc(INT64 n, INT64 d)
{
	INT64 q = (INT64)((double)n / (double)d);
	INT64 r = n - q * d;
	if (n >= 0) {
		if (r < 0) { q--; r += d; }
		if (r >= d) q++;
	} else {
		if (r > 0) { q++; r -= d; }
		if (r <= -d) q--;
	}
	return q;
}

// same, with the estimate from a precomputed 1 / d (one divide per triangle
// for all its gradients); still exact for |n| < 2^52
static inline INT64 div_trunc_inv(INT64 n, INT64 d, double inv)
{
	INT64 q = (INT64)((double)n * inv);
	INT64 r = n - q * d;
	if (n >= 0) {
		while (r < 0) { q--; r += d; }
		while (r >= d) { q++; r -= d; }
	} else {
		while (r > 0) { q++; r -= d; }
		while (r <= -d) { q--; r += d; }
	}
	return q;
}

// smallest x with A*x + E >= 0 (A > 0)
static inline INT64 edge_xmin(INT64 A, INT64 E)
{
	INT64 n = -E;	// x >= n / A
	return (n >= 0) ? (n + A - 1) / A : -((-n) / A);
}

// largest x with A*x + E >= 0 (A < 0)
static inline INT64 edge_xmax(INT64 A, INT64 E)
{
	INT64 d = -A;	// x <= E / d
	return (E >= 0) ? E / d : -((-E + d - 1) / d);
}

static void draw_triangle(const vertex *v0, const vertex *v1, const vertex *v2,
	INT32 gouraud, INT32 textured, INT32 raw, INT32 semi, const tex_env *te, INT32 abr)
{
	if (skip_rows == 3) return;

	// hardware rejects large primitives
	INT32 minx = v0->x, maxx = v0->x, miny = v0->y, maxy = v0->y;
	if (v1->x < minx) minx = v1->x;
	if (v1->x > maxx) maxx = v1->x;
	if (v2->x < minx) minx = v2->x;
	if (v2->x > maxx) maxx = v2->x;
	if (v1->y < miny) miny = v1->y;
	if (v1->y > maxy) maxy = v1->y;
	if (v2->y < miny) miny = v2->y;
	if (v2->y > maxy) maxy = v2->y;

	if (maxx - minx >= 1024 || maxy - miny >= 512) return;

	INT64 area = (INT64)(v1->x - v0->x) * (v2->y - v0->y) - (INT64)(v2->x - v0->x) * (v1->y - v0->y);
	if (area == 0) return;

	const vertex *a = v0, *b = v1, *c = v2;
	if (area < 0) { b = v2; c = v1; area = -area; }

	// clip bounding box (bottom/right edges are exclusive)
	INT32 x0 = minx, x1 = maxx - 1, y0 = miny, y1 = maxy - 1;
	if (x0 < gpu.clip_x1) x0 = gpu.clip_x1;
	if (y0 < gpu.clip_y1) y0 = gpu.clip_y1;
	if (x1 > gpu.clip_x2) x1 = gpu.clip_x2;
	if (y1 > gpu.clip_y2) y1 = gpu.clip_y2;
	if (x0 > x1 || y0 > y1) return;

	// edge functions: e(x,y) = A*x + B*y + C, inside when > 0 (or == 0 on top-left edges)
	INT64 A[3], B[3], C[3], bias[3];
	A[0] = b->y - c->y; B[0] = c->x - b->x;
	A[1] = c->y - a->y; B[1] = a->x - c->x;
	A[2] = a->y - b->y; B[2] = b->x - a->x;

	C[0] = (INT64)b->x * c->y - (INT64)c->x * b->y;
	C[1] = (INT64)c->x * a->y - (INT64)a->x * c->y;
	C[2] = (INT64)a->x * b->y - (INT64)b->x * a->y;

	// top-left rule bias: include left edges (A > 0) and horizontal top edges
	// (A == 0, B > 0: the edge function grows downwards), exclude right / bottom
	for (INT32 i = 0; i < 3; i++)
		bias[i] = ((A[i] > 0) || (A[i] == 0 && B[i] > 0)) ? 0 : -1;

	// attribute gradients in 16.16 fixed point
	// attr(x,y) = attr(a) + d/dx * (x - ax) + d/dy * (y - ay)
	INT64 dx1 = b->x - a->x, dy1 = b->y - a->y;
	INT64 dx2 = c->x - a->x, dy2 = c->y - a->y;

#define GRAD(field, ddx, ddy) { \
		INT64 d1 = b->field - a->field, d2 = c->field - a->field; \
		ddx = div_trunc_inv((d1 * dy2 - d2 * dy1) * 65536, area, inv_area); \
		ddy = div_trunc_inv((d2 * dx1 - d1 * dx2) * 65536, area, inv_area); \
	}

	const double inv_area = 1.0 / (double)area;
	INT64 drdx = 0, drdy = 0, dgdx = 0, dgdy = 0, dbdx = 0, dbdy = 0;
	INT64 dudx = 0, dudy = 0, dvdx = 0, dvdy = 0;

	if (gouraud) {
		GRAD(r, drdx, drdy)
		GRAD(g, dgdx, dgdy)
		GRAD(b, dbdx, dbdy)
	}
	if (textured) {
		GRAD(u, dudx, dudy)
		GRAD(v, dvdx, dvdy)
	}
#undef GRAD

	INT32 dither = gpu.dither && (gouraud || (textured && !raw));
	span_fn span = get_span_fn(textured, gouraud, te->tp);
	tex_env tl = *te;
	span_tex_fn span_tex = (textured && !gouraud && te->tp < 3) ? get_span_tex_fn(te->tp, dvdx == 0, raw, dither, semi, a->r, a->g, a->b, area / 2, &tl) : NULL;

	// Edge stepping: for each sloped edge keep its span limit for the current
	// row as quotient q and remainder r, updated per row without dividing.
	//   A > 0 (left edge):  x >= ceil(-E / A),  -E = q * A - r,  0 <= r < A
	//   A < 0 (right edge): x <= floor(E / d),   E = q * d + r,  0 <= r < d,  d = -A
	// E grows by B per row; B = bq * d + br (floor division, 0 <= br < d).
	// everything here fits in 32 bits (|x|, |y| < 4096, |A| < 512, |B| < 1024),
	// and the edges are sorted into left / right / horizontal once
	struct edge_step { INT32 q, r, d, bq, br; };
	edge_step le[3], re[3], he[3];
	INT32 nl = 0, nr = 0, nh = 0;

	// a drawing thread doing every other row starts on its first one and steps two at a time
	INT32 ystep = 1;
	if (skip_rows) {
		if (ROW_SKIPPED(y0)) y0++;
		if (y0 > y1) return;
		ystep = 2;
	}

	for (INT32 i = 0; i < 3; i++) {
		INT64 E = B[i] * y0 + C[i] + bias[i];
		INT64 Bs = B[i] * ystep;
		if (A[i] > 0) {
			edge_step *e = &le[nl++];
			INT64 d = A[i];
			INT64 q = edge_xmin(d, E);
			INT64 nb = -Bs;							// -E changes by -B per row
			INT64 bq = (nb >= 0) ? nb / d : -((-nb + d - 1) / d);
			e->q = (INT32)q; e->r = (INT32)(q * d + E);	// q * A - (-E)
			e->d = (INT32)d; e->bq = (INT32)bq; e->br = (INT32)(nb - bq * d);	// 0 <= br < d
		} else if (A[i] < 0) {
			edge_step *e = &re[nr++];
			INT64 d = -A[i];
			INT64 q = edge_xmax(A[i], E);
			INT64 bq = (Bs >= 0) ? Bs / d : -((-Bs + d - 1) / d);
			e->q = (INT32)q; e->r = (INT32)(E - q * d);
			e->d = (INT32)d; e->bq = (INT32)bq; e->br = (INT32)(Bs - bq * d);
		} else {
			edge_step *e = &he[nh++];
			e->q = (INT32)E;						// horizontal: inside when E >= 0
			e->bq = (INT32)Bs;
		}
	}

	for (INT32 y = y0; y <= y1; y += ystep)
	{
		INT32 xs = x0, xe = x1;

		for (INT32 k = 0; k < nl; k++) {
			edge_step *e = &le[k];
			if (e->q > xs) xs = e->q;
			// -E' = -E + nb: q' * A - r' with the remainder kept in range
			INT32 rr = e->r - e->br, q = e->q + e->bq;
			if (rr < 0) { rr += e->d; q++; }
			e->q = q; e->r = rr;
		}
		for (INT32 k = 0; k < nr; k++) {
			edge_step *e = &re[k];
			if (e->q < xe) xe = e->q;
			INT32 rr = e->r + e->br, q = e->q + e->bq;
			if (rr >= e->d) { rr -= e->d; q++; }
			e->q = q; e->r = rr;
		}
		for (INT32 k = 0; k < nh; k++) {
			if (he[k].q < 0) xs = xe + 1;
			he[k].q += he[k].bq;
		}

		if (xs > xe) continue;

		INT64 px = xs - a->x, py = y - a->y;

		INT64 r = 0, g = 0, bb = 0, u = 0, v = 0;
		if (gouraud) {
			r  = ((INT64)a->r << 16) + drdx * px + drdy * py + 0x8000;
			g  = ((INT64)a->g << 16) + dgdx * px + dgdy * py + 0x8000;
			bb = ((INT64)a->b << 16) + dbdx * px + dbdy * py + 0x8000;
		}
		if (textured) {
			u = ((INT64)a->u << 16) + dudx * px + dudy * py + 0x8000;
			v = ((INT64)a->v << 16) + dvdx * px + dvdy * py + 0x8000;
		}

		if (span_tex)
			span_tex(y, (INT32)xs, (INT32)xe, u, v, dudx, dvdx, abr, &tl);
		else if (!textured && !gouraud)
			draw_span_flat(y, (INT32)xs, (INT32)xe, a->r, a->g, a->b, semi, abr, dither);
		else
			span(y, (INT32)xs, (INT32)xe, r, g, bb, u, v, drdx, dgdx, dbdx, dudx, dvdx,
				a->r, a->g, a->b, raw, semi, dither, abr, te);
	}
}

// ---------------------------------------------------------------------------
// tpage helpers

static void set_tpage(UINT32 tpage, INT32 from_e1)
{
	const UINT32 raw = tpage;
	tpage = gpu_fix_tpage(tpage);

	gpu.tx = (tpage & 0x0f) << 6;
	gpu.ty = ((tpage & 0x10) << 4) | ((tpage & 0x800) >> 2);
	gpu.abr = (tpage >> 5) & 3;
	gpu.tp = (tpage >> 7) & 3;
	gpu.ti = (gpu_type == 1) ? ((tpage >> 14) & 1) : 0;

	if (from_e1) {
		gpu.dither = (tpage >> 9) & 1;
		gpu.draw_display = (tpage >> 10) & 1;
		gpu.ix = (tpage >> 12) & 1;
		gpu.iy = (tpage >> 13) & 1;
	}
	if (!gpu_threaded) gpu.status = gpu_status_tpage(gpu.status, raw, tpage, from_e1);
}

static inline void read_xy(UINT32 w, INT32 *x, INT32 *y)
{
	*x = sext11(w) + gpu.off_x;
	*y = sext11(w >> 16) + gpu.off_y;
}

static inline void read_rgb(UINT32 w, vertex *v)
{
	v->r = w & 0xff; v->g = (w >> 8) & 0xff; v->b = (w >> 16) & 0xff;
}

// ---------------------------------------------------------------------------
// polygons

static void cmd_polygon()
{
	UINT32 c = gpu.cmd[0] >> 24;
	INT32 gouraud = (c >> 4) & 1;
	INT32 quad = (c >> 3) & 1;
	INT32 textured = (c >> 2) & 1;
	INT32 semi = (c >> 1) & 1;
	INT32 raw = c & 1;
	INT32 nv = quad ? 4 : 3;

	vertex v[4];
	tex_env te;
	INT32 idx = 0;

	memset(v, 0, sizeof(v));
	memset(&te, 0, sizeof(te));

	for (INT32 i = 0; i < nv; i++) {
		if (i == 0 || gouraud) read_rgb(gpu.cmd[idx++], &v[i]);
		else { v[i].r = v[0].r; v[i].g = v[0].g; v[i].b = v[0].b; }

		read_xy(gpu.cmd[idx++], &v[i].x, &v[i].y);

		if (textured) {
			UINT32 w = gpu.cmd[idx++];
			v[i].u = w & 0xff;
			v[i].v = (w >> 8) & 0xff;
			if (i == 0) {
				te.clut_x = ((w >> 16) & 0x3f) << 4;
				te.clut_y = (w >> 22) & 0x3ff;
			}
			if (i == 1) set_tpage(w >> 16, 0);
		}
	}

	te.tx = gpu.tx; te.ty = gpu.ty; te.tp = (gpu.ti && gpu.tp < 2) ? gpu.tp + 3 : gpu.tp;

	if (!gouraud) {
		for (INT32 i = 1; i < nv; i++) { v[i].r = v[0].r; v[i].g = v[0].g; v[i].b = v[0].b; }
	}

	draw_triangle(&v[0], &v[1], &v[2], gouraud, textured, raw, semi, &te, gpu.abr);
	if (quad) draw_triangle(&v[1], &v[2], &v[3], gouraud, textured, raw, semi, &te, gpu.abr);
}

// ---------------------------------------------------------------------------
// lines

static void draw_line(INT32 x0, INT32 y0, UINT32 c0, INT32 x1, INT32 y1, UINT32 c1, INT32 gouraud, INT32 semi)
{
	if (skip_rows == 3) return;

	INT32 dx = x1 - x0, dy = y1 - y0;
	INT32 adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;

	if (adx >= 1024 || ady >= 512) return;

	INT32 steps = adx > ady ? adx : ady;

	INT32 r0 = c0 & 0xff, g0 = (c0 >> 8) & 0xff, b0 = (c0 >> 16) & 0xff;
	INT32 r1 = c1 & 0xff, g1 = (c1 >> 8) & 0xff, b1 = (c1 >> 16) & 0xff;
	if (!gouraud) { r1 = r0; g1 = g0; b1 = b0; }

	INT64 fx = (INT64)x0 << 16, fy = (INT64)y0 << 16;
	INT64 sx = steps ? ((INT64)dx << 16) / steps : 0;
	INT64 sy = steps ? ((INT64)dy << 16) / steps : 0;
	INT32 dither = gpu.dither && gouraud;

	// round towards the major axis start like the hardware does
	fx += 0x8000; fy += 0x8000;

	for (INT32 i = 0; i <= steps; i++)
	{
		INT32 x = (INT32)(fx >> 16), y = (INT32)(fy >> 16);

		if (x >= gpu.clip_x1 && x <= gpu.clip_x2 && y >= gpu.clip_y1 && y <= gpu.clip_y2 && !ROW_SKIPPED(y)) {
			INT32 r = r0, g = g0, b = b0;
			if (gouraud && steps) {
				r = r0 + ((r1 - r0) * i) / steps;
				g = g0 + ((g1 - g0) * i) / steps;
				b = b0 + ((b1 - b0) * i) / steps;
			}
			plot(x, y, rgb_to_555(r, g, b, x, y, dither), semi, gpu.abr);
		}

		fx += sx; fy += sy;
	}
}

static void cmd_line()
{
	UINT32 c = gpu.cmd[0] >> 24;
	INT32 gouraud = (c >> 4) & 1;
	INT32 semi = (c >> 1) & 1;

	INT32 x0, y0, x1, y1;
	UINT32 c0 = gpu.cmd[0] & 0xffffff, c1;

	read_xy(gpu.cmd[1], &x0, &y0);
	if (gouraud) {
		c1 = gpu.cmd[2] & 0xffffff;
		read_xy(gpu.cmd[3], &x1, &y1);
	} else {
		c1 = c0;
		read_xy(gpu.cmd[2], &x1, &y1);
	}

	draw_line(x0, y0, c0, x1, y1, c1, gouraud, semi);
}

// ---------------------------------------------------------------------------
// rectangles

static void cmd_rect()
{
	UINT32 c = gpu.cmd[0] >> 24;
	INT32 size = (c >> 3) & 3;
	INT32 textured = (c >> 2) & 1;
	INT32 semi = (c >> 1) & 1;
	INT32 raw = c & 1;
	INT32 idx = 1;

	INT32 x, y, w, h;
	INT32 u0 = 0, v0 = 0;
	tex_env te;

	INT32 r = gpu.cmd[0] & 0xff, g = (gpu.cmd[0] >> 8) & 0xff, b = (gpu.cmd[0] >> 16) & 0xff;

	read_xy(gpu.cmd[idx++], &x, &y);

	// a rectangle's position wraps to 11 bits again once the offset is added
	// (polygons don't): KKND Krossfire's map is at x = 928 - 1248, offset -928
	x = sext11(x);
	y = sext11(y);

	te.tx = gpu.tx; te.ty = gpu.ty; te.tp = (gpu.ti && gpu.tp < 2) ? gpu.tp + 3 : gpu.tp;
	te.clut_x = te.clut_y = 0;

	if (textured) {
		UINT32 t = gpu.cmd[idx++];
		u0 = t & 0xff;
		v0 = (t >> 8) & 0xff;
		te.clut_x = ((t >> 16) & 0x3f) << 4;
		te.clut_y = (t >> 22) & 0x3ff;
	}

	switch (size) {
		case 0: w = gpu.cmd[idx] & 0x3ff; h = (gpu.cmd[idx] >> 16) & 0x1ff; break;
		case 1: w = h = 1; break;
		case 2: w = h = 8; break;
		default: w = h = 16; break;
	}

	INT32 du = gpu.ix ? -1 : 1;
	INT32 dv = gpu.iy ? -1 : 1;

	// clip horizontally once, then reuse the triangle span filler (no dithering)
	INT32 xs = x, xe = x + w - 1;
	if (xs < gpu.clip_x1) xs = gpu.clip_x1;
	if (xe > gpu.clip_x2) xe = gpu.clip_x2;
	if (xs > xe) return;

	span_fn span = get_span_fn(textured, 0, te.tp);
	span_tex_fn span_tex = (textured && te.tp < 3) ? get_span_tex_fn(te.tp, 1, raw, 0, semi, r, g, b, (INT64)(xe - xs + 1) * h, &te) : NULL;
	INT64 ustart = ((INT64)(u0 + (xs - x) * du) << 16) + 0x8000;

	for (INT32 yy = 0; yy < h; yy++)
	{
		INT32 py = y + yy;
		if (py < gpu.clip_y1 || py > gpu.clip_y2 || ROW_SKIPPED(py)) continue;

		INT64 vv = ((INT64)(v0 + yy * dv) << 16) + 0x8000;
		if (span_tex)
			span_tex(py, xs, xe, ustart, vv, (INT64)du << 16, 0, gpu.abr, &te);
		else if (!textured)
			draw_span_flat(py, xs, xe, r, g, b, semi, gpu.abr, 0);
		else
			span(py, xs, xe, 0, 0, 0, ustart, vv, 0, 0, 0, (INT64)du << 16, 0, r, g, b, raw, semi, 0, gpu.abr, &te);
	}
}

// ---------------------------------------------------------------------------
// VRAM operations

static void cmd_fill()
{
	UINT32 col = gpu.cmd[0];
	UINT16 c = ((col >> 3) & 0x1f) | (((col >> 11) & 0x1f) << 5) | (((col >> 19) & 0x1f) << 10);

	INT32 x = gpu.cmd[1] & 0x3f0;
	INT32 y = (gpu.cmd[1] >> 16) & vram_ymask;
	INT32 w = ((gpu.cmd[2] & 0x3ff) + 15) & ~15;
	INT32 h = (gpu.cmd[2] >> 16) & vram_ymask;

	for (INT32 yy = 0; yy < h; yy++) {
		if (ROW_SKIPPED(y + yy)) continue;
		for (INT32 xx = 0; xx < w; xx++)
			*VRAM(x + xx, y + yy) = c;
	}
}

static void cmd_copy()
{
	INT32 sx = gpu.cmd[1] & 0x3ff, sy = (gpu.cmd[1] >> 16) & vram_ymask;
	INT32 dx = gpu.cmd[2] & 0x3ff, dy = (gpu.cmd[2] >> 16) & vram_ymask;
	INT32 w = ((gpu.cmd[3] - 1) & 0x3ff) + 1;
	INT32 h = (((gpu.cmd[3] >> 16) - 1) & vram_ymask) + 1;

	// onto itself without setting mask bits changes nothing (a common "draw sync")
	if (sx == dx && sy == dy && !gpu.set_mask) return;

	for (INT32 yy = 0; yy < h; yy++) {
		if (ROW_SKIPPED(dy + yy)) continue;
		for (INT32 xx = 0; xx < w; xx++) {
			UINT16 s = *VRAM(sx + xx, sy + yy);
			UINT16 *d = VRAM(dx + xx, dy + yy);
			if (gpu.check_mask && (*d & 0x8000)) continue;
			*d = s | (gpu.set_mask ? 0x8000 : 0);
		}
	}
}

static void start_transfer(INT32 mode)
{
	gpu.xfer_x = gpu.cmd[1] & 0x3ff;
	gpu.xfer_y = (gpu.cmd[1] >> 16) & vram_ymask;
	gpu.xfer_w = ((gpu.cmd[2] - 1) & 0x3ff) + 1;
	gpu.xfer_h = (((gpu.cmd[2] >> 16) - 1) & vram_ymask) + 1;
	gpu.xfer_cx = 0;
	gpu.xfer_cy = 0;
	gpu.xfer_mode = mode;

	if (mode == 2 && !gpu_threaded) gpu.status |= 1 << 27;	// (else the CPU side keeps it)
}

static void transfer_write_pixel(UINT16 p)
{
	UINT16 *d = VRAM(gpu.xfer_x + gpu.xfer_cx, gpu.xfer_y + gpu.xfer_cy);
	if (!ROW_SKIPPED(gpu.xfer_y + gpu.xfer_cy) && !(gpu.check_mask && (*d & 0x8000)))
		*d = p | (gpu.set_mask ? 0x8000 : 0);

	if (++gpu.xfer_cx >= gpu.xfer_w) {
		gpu.xfer_cx = 0;
		if (++gpu.xfer_cy >= gpu.xfer_h) gpu.xfer_mode = 0;
	}
}

static inline UINT16 transfer_read_pixel()	// (only the CPU side's copy is used)
{
	UINT16 p = *VRAM(gpu.xfer_x + gpu.xfer_cx, gpu.xfer_y + gpu.xfer_cy);

	if (++gpu.xfer_cx >= gpu.xfer_w) {
		gpu.xfer_cx = 0;
		if (++gpu.xfer_cy >= gpu.xfer_h) {
			gpu.xfer_mode = 0;
			gpu.status &= ~(1 << 27);
		}
	}
	return p;
}

// ---------------------------------------------------------------------------
// GP0

static INT32 command_length(UINT32 c)
{
	if (c >= 0x20 && c < 0x40) {
		INT32 nv = (c & 8) ? 4 : 3;
		INT32 tex = (c & 4) ? 1 : 0;
		INT32 g = (c & 0x10) ? 1 : 0;
		return 1 + nv * (1 + tex) + (g ? nv - 1 : 0);
	}
	if (c >= 0x40 && c < 0x60) {
		return (c & 0x10) ? 4 : 3; // polylines are handled separately
	}
	if (c >= 0x60 && c < 0x80) {
		INT32 size = (c >> 3) & 3;
		return 2 + ((c & 4) ? 1 : 0) + (size == 0 ? 1 : 0);
	}
	if (c >= 0x80 && c < 0xa0) return 4;
	if (c >= 0xa0 && c < 0xe0) return 3;
	if (c == 0x02) return 3;
	return 1;
}

static void execute_command()
{
	UINT32 c = gpu.cmd[0] >> 24;

	if (c >= 0x20 && c < 0x40) { cmd_polygon(); return; }
	if (c >= 0x40 && c < 0x60) { cmd_line(); return; }
	if (c >= 0x60 && c < 0x80) { cmd_rect(); return; }
	if (c >= 0x80 && c < 0xa0) { cmd_copy(); return; }
	if (c >= 0xa0 && c < 0xc0) { start_transfer(1); return; }
	if (c >= 0xc0 && c < 0xe0) { start_transfer(2); return; }

	switch (c) {
		case 0x02: cmd_fill(); break;
		case 0x1f:
			if (!gpu_threaded) {
				gpu.status |= 1 << 24;
				PsxSetIRQ(PSX_IRQ_GPU);
			}
		break;
		case 0xe1: set_tpage(gpu.cmd[0] & 0xffffff, 1); break;
		case 0xe2: {
			UINT32 d = gpu.cmd[0];
			gpu.twmx = d & 0x1f;
			gpu.twmy = (d >> 5) & 0x1f;
			gpu.twox = (d >> 10) & 0x1f;
			gpu.twoy = (d >> 15) & 0x1f;
		}
		break;
		case 0xe3:
			gpu.clip_x1 = gpu.cmd[0] & 1023;
			gpu.clip_y1 = gpu_area_y(gpu.cmd[0]);
		break;
		case 0xe4:
			gpu.clip_x2 = gpu.cmd[0] & 1023;
			gpu.clip_y2 = gpu_area_y(gpu.cmd[0]);
		break;
		case 0xe5:
			gpu.off_x = sext11(gpu.cmd[0]);
			gpu.off_y = sext11(gpu_offset_y(gpu.cmd[0]));
		break;
		case 0xe6:
			gpu.set_mask = gpu.cmd[0] & 1;
			gpu.check_mask = (gpu.cmd[0] >> 1) & 1;
			if (!gpu_threaded) gpu.status = (gpu.status & ~(3 << 11)) | ((gpu.cmd[0] & 3) << 11);
		break;
	}
}

static void polyline_word(UINT32 data)
{
	if ((data & 0xf000f000) == 0x50005000) {
		gpu.pl_active = 0;
		return;
	}

	if (gpu.pl_gouraud && gpu.pl_have_color) {
		gpu.pl_color = data & 0xffffff;
		gpu.pl_have_color = 0;
		return;
	}

	INT32 x, y;
	read_xy(data, &x, &y);

	if (gpu.pl_last_x != 0x7fffffff) {
		UINT32 col = gpu.pl_gouraud ? gpu.pl_color : gpu.pl_last_color;
		draw_line(gpu.pl_last_x, gpu.pl_last_y, gpu.pl_last_color, x, y, col, gpu.pl_gouraud, gpu.pl_semi);
		gpu.pl_last_color = col;
	}

	gpu.pl_last_x = x;
	gpu.pl_last_y = y;
	gpu.pl_have_color = gpu.pl_gouraud;
}

static void gp0_exec(UINT32 data)
{
	if (gpu.xfer_mode == 1) {
		transfer_write_pixel(data & 0xffff);
		if (gpu.xfer_mode == 1) transfer_write_pixel(data >> 16);
		return;
	}

	if (gpu.pl_active) {
		polyline_word(data);
		return;
	}

	if (gpu.cmd_len == 0) {
		UINT32 c = data >> 24;

		if (c >= 0x40 && c < 0x60 && (c & 0x08)) {
			// polyline
			gpu.pl_active = 1;
			gpu.pl_gouraud = (c >> 4) & 1;
			gpu.pl_semi = (c >> 1) & 1;
			gpu.pl_have_color = 0;
			gpu.pl_color = data & 0xffffff;
			gpu.pl_last_color = data & 0xffffff;
			gpu.pl_last_x = 0x7fffffff;
			gpu.pl_last_y = 0;
			return;
		}

		gpu.cmd_need = command_length(c);
	}

	gpu.cmd[gpu.cmd_len++] = data;

	if (gpu.cmd_len >= gpu.cmd_need) {
		execute_command();
		gpu.cmd_len = 0;
	}
}

#undef ROW_SKIPPED
