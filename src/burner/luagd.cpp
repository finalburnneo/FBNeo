// luagd.cpp - built-in, dependency-free lua-gd simulator
//
// Lua scripts that use "gd" no longer needs a bunch of support dlls to run
// (gd.dll, libgd2.dll, freetype6.dll, libpng* and so on..)

// Supported:
//   gd.create / createPalette / createTrueColor
//   gd.createFromPng / Gif / Jpeg / Gd  (and the ...Str variants)
//   im:png / pngEx / pngStr / pngStrEx / gd / gdStr
//   colours: colorAllocate(Alpha), colorClosest(Alpha), colorExact(Alpha),
//            colorResolve(Alpha), colorDeallocate, colorTransparent,
//            getTransparent, colorsTotal, red/green/blue/alpha,
//            gd.trueColor / gd.trueColorAlpha
//   pixels/drawing: getPixel, setPixel, line, dashedLine, rectangle,
//            filledRectangle, polygon, openPolygon, filledPolygon, arc,
//            filledArc, ellipse, filledEllipse, fill, fillToBorder,
//            setThickness, setClip, getClip, boundsSafe,
//            alphaBlending, saveAlpha
//   copying: copy, copyResized, copyResampled, copyMerge, copyMergeGray
//   misc: sizeX, sizeY, sizeXY, isTrueColor, trueColor
//
// Not supported: (will cause an error)
// text (string/char/stringFT)
// JPG/GIF writing, progressive JPG loading
// brushes/tiles/styles
// If this is needed, contact dinkc64 @ github or dink @ the neo-source forum!

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <vector>
#include <algorithm>

extern "C" {
	#include "lua.h"
	#include "lauxlib.h"
}
#include "spng.h"
#include "luagd.h"

#ifndef M_PI
#define M_PI		3.14159265358979323846
#endif
#ifndef M_SQRT1_2
#define M_SQRT1_2	0.70710678118654752440
#endif

#define GD_META			"gdImage.builtin"
#define GD_MAXCOLORS	256
#define GD_ALPHAMAX		127
#define GD_MAXDIM		16384

// gd truecolor packing: alpha is 7 bit, 0 = opaque, 127 = transparent
#define TC(r,g,b,a)		((int)(((unsigned)(a) << 24) | ((r) << 16) | ((g) << 8) | (b)))
#define TC_A(c)			(((c) >> 24) & 0x7f)
#define TC_R(c)			(((c) >> 16) & 0xff)
#define TC_G(c)			(((c) >>  8) & 0xff)
#define TC_B(c)			( (c)        & 0xff)

// filledArc styles (same values as libgd)
#define GD_PIE		0
#define GD_CHORD	1
#define GD_NOFILL	2
#define GD_EDGED	4

typedef unsigned char u8;

struct gdImg {
	int sx, sy;
	int trueColor;
	int *px;					// truecolor: packed ARGB, palette: index
	int transparent;			// -1 = none
	int alphaBlending;
	int saveAlpha;
	int thickness;
	int cx1, cy1, cx2, cy2;		// clip rect (inclusive)
	// palette
	int colorsTotal;
	u8 red[GD_MAXCOLORS], green[GD_MAXCOLORS], blue[GD_MAXCOLORS], alpha[GD_MAXCOLORS];
	u8 open[GD_MAXCOLORS];
};


// image object

static gdImg *img_push(lua_State *L, int sx, int sy, int trueColor)
{
	if (sx <= 0 || sy <= 0 || sx > GD_MAXDIM || sy > GD_MAXDIM) {
		luaL_error(L, "gd: invalid image size %dx%d", sx, sy);
		return NULL;
	}

	gdImg *im = (gdImg*)lua_newuserdata(L, sizeof(gdImg));
	memset(im, 0, sizeof(gdImg));
	im->px = (int*)calloc((size_t)sx * sy, sizeof(int));
	if (!im->px) {
		luaL_error(L, "gd: out of memory");
		return NULL;
	}
	im->sx = sx;
	im->sy = sy;
	im->trueColor = trueColor;
	im->transparent = -1;
	im->alphaBlending = trueColor ? 1 : 0;
	im->saveAlpha = 0;
	im->thickness = 1;
	im->cx1 = 0; im->cy1 = 0; im->cx2 = sx - 1; im->cy2 = sy - 1;
	for (int i = 0; i < GD_MAXCOLORS; i++) im->open[i] = 1;

	luaL_getmetatable(L, GD_META);
	lua_setmetatable(L, -2);
	return im;
}

static gdImg *img_check(lua_State *L, int idx)
{
	gdImg *im = (gdImg*)luaL_checkudata(L, idx, GD_META);
	if (!im->px) luaL_error(L, "gd: image already freed");
	return im;
}

static int img_gc(lua_State *L)
{
	gdImg *im = (gdImg*)luaL_checkudata(L, 1, GD_META);
	if (im->px) {
		free(im->px);
		im->px = NULL;
	}
	return 0;
}

static int img_tostring(lua_State *L)
{
	gdImg *im = (gdImg*)luaL_checkudata(L, 1, GD_META);
	lua_pushfstring(L, "gdImage (%dx%d, %s)", im->sx, im->sy, im->trueColor ? "truecolor" : "palette");
	return 1;
}


// colour helpers

static int alpha_blend(int dst, int src)
{
	int sa = TC_A(src);
	if (sa == 0) return src;
	if (sa == GD_ALPHAMAX) return dst;
	int da = TC_A(dst);
	if (da == GD_ALPHAMAX) return src;

	int sw = GD_ALPHAMAX - sa;
	int dw = (GD_ALPHAMAX - da) * sa / GD_ALPHAMAX;
	int tw = sw + dw;
	int a = sa * da / GD_ALPHAMAX;
	int r = (TC_R(src) * sw + TC_R(dst) * dw) / tw;
	int g = (TC_G(src) * sw + TC_G(dst) * dw) / tw;
	int b = (TC_B(src) * sw + TC_B(dst) * dw) / tw;
	return TC(r, g, b, a);
}

// colour value (in im's colour space) -> packed truecolor
static int color_to_tc(const gdImg *im, int c)
{
	if (im->trueColor) return c;
	if (c < 0 || c >= GD_MAXCOLORS) return TC(0, 0, 0, GD_ALPHAMAX);
	return TC(im->red[c], im->green[c], im->blue[c], im->alpha[c]);
}

static int pal_exact(const gdImg *im, int r, int g, int b, int a)
{
	for (int i = 0; i < im->colorsTotal; i++) {
		if (im->open[i]) continue;
		if (im->red[i] == r && im->green[i] == g && im->blue[i] == b && im->alpha[i] == a) return i;
	}
	return -1;
}

static int pal_closest(const gdImg *im, int r, int g, int b, int a)
{
	int best = -1;
	long bestDist = 0;
	for (int i = 0; i < im->colorsTotal; i++) {
		if (im->open[i]) continue;
		long rd = im->red[i] - r, gd = im->green[i] - g, bd = im->blue[i] - b, ad = im->alpha[i] - a;
		long dist = rd * rd + gd * gd + bd * bd + ad * ad;
		if (best < 0 || dist < bestDist) {
			best = i;
			bestDist = dist;
		}
	}
	return best;
}

static int pal_allocate(gdImg *im, int r, int g, int b, int a)
{
	int ct = -1;
	for (int i = 0; i < im->colorsTotal; i++) {
		if (im->open[i]) { ct = i; break; }
	}
	if (ct < 0) {
		if (im->colorsTotal >= GD_MAXCOLORS) return -1;
		ct = im->colorsTotal++;
	}
	im->red[ct] = r; im->green[ct] = g; im->blue[ct] = b; im->alpha[ct] = a;
	im->open[ct] = 0;
	return ct;
}

static int pal_resolve(gdImg *im, int r, int g, int b, int a)
{
	int c = pal_exact(im, r, g, b, a);
	if (c >= 0) return c;
	c = pal_allocate(im, r, g, b, a);
	if (c >= 0) return c;
	return pal_closest(im, r, g, b, a);
}

// packed truecolor -> colour value usable in im
static int tc_to_color(gdImg *im, int tc)
{
	if (im->trueColor) return tc;
	return pal_resolve(im, TC_R(tc), TC_G(tc), TC_B(tc), TC_A(tc));
}


// pixel primitives

static inline int in_bounds(const gdImg *im, int x, int y)
{
	return x >= 0 && y >= 0 && x < im->sx && y < im->sy;
}

static inline int get_raw(const gdImg *im, int x, int y)
{
	if (!in_bounds(im, x, y)) return 0;
	return im->px[y * im->sx + x];
}

static inline int get_tc(const gdImg *im, int x, int y)
{
	return color_to_tc(im, get_raw(im, x, y));
}

static void set_pixel_1(gdImg *im, int x, int y, int c)
{
	if (x < im->cx1 || x > im->cx2 || y < im->cy1 || y > im->cy2) return;
	if (!in_bounds(im, x, y)) return;
	int *p = &im->px[y * im->sx + x];
	if (im->trueColor) {
		*p = im->alphaBlending ? alpha_blend(*p, c) : c;
	} else {
		if (c < 0 || c >= GD_MAXCOLORS) return;
		*p = c;
	}
}

static void set_pixel(gdImg *im, int x, int y, int c)
{
	if (im->thickness <= 1) {
		set_pixel_1(im, x, y, c);
		return;
	}
	int h = im->thickness / 2;
	for (int yy = y - h; yy < y - h + im->thickness; yy++)
		for (int xx = x - h; xx < x - h + im->thickness; xx++)
			set_pixel_1(im, xx, yy, c);
}

static void hline(gdImg *im, int x1, int x2, int y, int c)
{
	if (x1 > x2) std::swap(x1, x2);
	for (int x = x1; x <= x2; x++) set_pixel_1(im, x, y, c);
}

static void draw_line(gdImg *im, int x1, int y1, int x2, int y2, int c, int dashed)
{
	int dx = abs(x2 - x1), sx = x1 < x2 ? 1 : -1;
	int dy = -abs(y2 - y1), sy = y1 < y2 ? 1 : -1;
	int err = dx + dy;
	int n = 0;
	for (;;) {
		if (!dashed || ((n++ >> 2) & 1) == 0) set_pixel(im, x1, y1, c);
		if (x1 == x2 && y1 == y2) break;
		int e2 = 2 * err;
		if (e2 >= dy) { err += dy; x1 += sx; }
		if (e2 <= dx) { err += dx; y1 += sy; }
	}
}

struct gdPt { int x, y; };

static void fill_polygon(gdImg *im, const std::vector<gdPt> &p, int c)
{
	int n = (int)p.size();
	if (n < 1) return;
	if (n < 3) {
		draw_line(im, p[0].x, p[0].y, p[n - 1].x, p[n - 1].y, c, 0);
		return;
	}
	int miny = p[0].y, maxy = p[0].y;
	for (int i = 1; i < n; i++) {
		miny = std::min(miny, p[i].y);
		maxy = std::max(maxy, p[i].y);
	}
	miny = std::max(miny, im->cy1);
	maxy = std::min(maxy, im->cy2);

	std::vector<int> xs;
	for (int y = miny; y <= maxy; y++) {
		xs.clear();
		for (int i = 0; i < n; i++) {
			const gdPt &a = p[i], &b = p[(i + 1) % n];
			if (a.y == b.y) continue;
			int ya = a.y, yb = b.y, xa = a.x, xb = b.x;
			if (ya > yb) { std::swap(ya, yb); std::swap(xa, xb); }
			// half-open on the top edge, but include the very bottom row of the polygon
			if ((y >= ya && y < yb) || (y == maxy && y == yb)) {
				xs.push_back(xa + (int)floor((double)(y - ya) * (xb - xa) / (yb - ya) + 0.5));
			}
		}
		std::sort(xs.begin(), xs.end());
		for (size_t i = 0; i + 1 < xs.size(); i += 2)
			hline(im, xs[i], xs[i + 1], y, c);
	}
}

static void ellipse_points(int cx, int cy, int w, int h, int s, int e, std::vector<gdPt> &out)
{
	while (s < 0) s += 360;
	while (e < s) e += 360;
	if (e - s > 360) e = s + 360;
	for (int i = s; i <= e; i++) {
		double a = (i % 360) * M_PI / 180.0;
		gdPt pt;
		pt.x = cx + (int)floor(cos(a) * w / 2.0 + 0.5);
		pt.y = cy + (int)floor(sin(a) * h / 2.0 + 0.5);
		if (out.empty() || out.back().x != pt.x || out.back().y != pt.y) out.push_back(pt);
	}
}

static void draw_filled_ellipse(gdImg *im, int cx, int cy, int w, int h, int c)
{
	double a = w / 2.0, b = h / 2.0;
	if (a <= 0 || b <= 0) return;
	int ry = (int)b;
	for (int y = -ry; y <= ry; y++) {
		double t = 1.0 - (double)(y * y) / (b * b);
		if (t < 0) t = 0;
		int xr = (int)floor(a * sqrt(t) + 0.5);
		hline(im, cx - xr, cx + xr, cy + y, c);
	}
}

static void draw_ellipse(gdImg *im, int cx, int cy, int w, int h, int c)
{
	std::vector<gdPt> pts;
	ellipse_points(cx, cy, w, h, 0, 360, pts);
	for (size_t i = 1; i < pts.size(); i++)
		draw_line(im, pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y, c, 0);
}

static void flood_fill(gdImg *im, int x, int y, int c, int border, int useBorder)
{
	if (!in_bounds(im, x, y)) return;
	int old = get_raw(im, x, y);
	if (!useBorder && old == c) return;

	// a fill colour that blends into itself never matches the target, so
	// fill with blending off (this is what libgd does as well)
	int saveBlend = im->alphaBlending;
	im->alphaBlending = 0;

	std::vector<u8> seen((size_t)im->sx * im->sy, 0);
	std::vector<gdPt> stack;
	gdPt p0 = { x, y };
	stack.push_back(p0);

	while (!stack.empty()) {
		gdPt p = stack.back();
		stack.pop_back();
		int px = p.x, py = p.y;
		if (!in_bounds(im, px, py)) continue;
		size_t o = (size_t)py * im->sx + px;
		if (seen[o]) continue;
		int cur = im->px[o];
		int match = useBorder ? (cur != border) : (cur == old);
		if (!match) continue;

		// scan left/right
		int l = px, r = px;
		while (l - 1 >= 0) {
			size_t oo = (size_t)py * im->sx + l - 1;
			int cc = im->px[oo];
			if (seen[oo] || !(useBorder ? (cc != border) : (cc == old))) break;
			l--;
		}
		while (r + 1 < im->sx) {
			size_t oo = (size_t)py * im->sx + r + 1;
			int cc = im->px[oo];
			if (seen[oo] || !(useBorder ? (cc != border) : (cc == old))) break;
			r++;
		}
		for (int xx = l; xx <= r; xx++) {
			seen[(size_t)py * im->sx + xx] = 1;
			set_pixel_1(im, xx, py, c);
			if (py > 0)          { gdPt q = { xx, py - 1 }; stack.push_back(q); }
			if (py < im->sy - 1) { gdPt q = { xx, py + 1 }; stack.push_back(q); }
		}
	}
	im->alphaBlending = saveBlend;
}


// gd (v2 "gd" format) strings, the format gui.gdoverlay / gui.gdscreenshot use

static void put16(std::vector<u8> &o, int v) { o.push_back((v >> 8) & 0xff); o.push_back(v & 0xff); }
static void put32(std::vector<u8> &o, int v) { put16(o, (v >> 16) & 0xffff); put16(o, v & 0xffff); }

static void img_to_gd(const gdImg *im, std::vector<u8> &o)
{
	o.clear();
	if (im->trueColor) {
		o.reserve(11 + (size_t)im->sx * im->sy * 4);
		put16(o, 0xfffe);
		put16(o, im->sx);
		put16(o, im->sy);
		o.push_back(1);
		put32(o, im->transparent);
		for (int i = 0; i < im->sx * im->sy; i++) put32(o, im->px[i]);
	} else {
		o.reserve(13 + GD_MAXCOLORS * 4 + (size_t)im->sx * im->sy);
		put16(o, 0xffff);
		put16(o, im->sx);
		put16(o, im->sy);
		o.push_back(0);
		put16(o, im->colorsTotal);
		put32(o, im->transparent);
		for (int i = 0; i < GD_MAXCOLORS; i++) {
			o.push_back(im->red[i]);
			o.push_back(im->green[i]);
			o.push_back(im->blue[i]);
			o.push_back(im->alpha[i]);
		}
		for (int i = 0; i < im->sx * im->sy; i++) o.push_back((u8)im->px[i]);
	}
}

static int get16(const u8 *p) { return (p[0] << 8) | p[1]; }
static int get32(const u8 *p) { return (int)(((unsigned)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]); }

static gdImg *img_from_gd(lua_State *L, const u8 *d, size_t len)
{
	if (len < 11 || d[0] != 0xff || (d[1] != 0xfe && d[1] != 0xff)) return NULL;
	int trueColor = (d[1] == 0xfe);
	int sx = get16(d + 2), sy = get16(d + 4);
	if (sx == 0 || sy == 0 || sx > GD_MAXDIM || sy > GD_MAXDIM) return NULL;

	if (trueColor) {
		if (d[6] != 1 || len < 11 + (size_t)sx * sy * 4) return NULL;
		gdImg *im = img_push(L, sx, sy, 1);
		im->transparent = get32(d + 7);
		const u8 *p = d + 11;
		for (int i = 0; i < sx * sy; i++, p += 4) im->px[i] = get32(p) & 0x7fffffff;
		return im;
	}

	if (len < 13 + GD_MAXCOLORS * 4 + (size_t)sx * sy || d[6] != 0) return NULL;
	gdImg *im = img_push(L, sx, sy, 0);
	im->colorsTotal = std::min(get16(d + 7), GD_MAXCOLORS);
	im->transparent = get32(d + 9);
	const u8 *p = d + 13;
	for (int i = 0; i < GD_MAXCOLORS; i++, p += 4) {
		im->red[i] = p[0]; im->green[i] = p[1]; im->blue[i] = p[2]; im->alpha[i] = p[3] & 0x7f;
		im->open[i] = (i >= im->colorsTotal);
	}
	for (int i = 0; i < sx * sy; i++) im->px[i] = *p++;
	return im;
}


// PNG via libspng

static gdImg *img_from_png(lua_State *L, const u8 *d, size_t len, const char **err)
{
	spng_ctx *ctx = spng_ctx_new(0);
	if (!ctx) { *err = "out of memory"; return NULL; }
	spng_set_crc_action(ctx, SPNG_CRC_USE, SPNG_CRC_USE);
	spng_set_png_buffer(ctx, d, len);

	struct spng_ihdr ihdr;
	size_t outSize = 0;
	if (spng_get_ihdr(ctx, &ihdr) || ihdr.width == 0 || ihdr.height == 0 ||
		ihdr.width > GD_MAXDIM || ihdr.height > GD_MAXDIM ||
		spng_decoded_image_size(ctx, SPNG_FMT_RGBA8, &outSize)) {
		spng_ctx_free(ctx);
		*err = "not a PNG file or unsupported PNG";
		return NULL;
	}

	std::vector<u8> buf(outSize);
	int ret = spng_decode_image(ctx, &buf[0], outSize, SPNG_FMT_RGBA8, SPNG_DECODE_TRNS);
	spng_ctx_free(ctx);
	if (ret) { *err = spng_strerror(ret); return NULL; }

	gdImg *im = img_push(L, ihdr.width, ihdr.height, 1);
	const u8 *p = &buf[0];
	for (int i = 0; i < im->sx * im->sy; i++, p += 4)
		im->px[i] = TC(p[0], p[1], p[2], GD_ALPHAMAX - (p[3] >> 1));
	return im;
}

static int img_to_png(const gdImg *im, int level, std::vector<u8> &out, const char **err)
{
	// alpha is written when saveAlpha is set, or if the image has a transparent colour
	int writeAlpha = im->saveAlpha || im->transparent >= 0;
	if (!im->trueColor && !writeAlpha) {
		for (int i = 0; i < im->colorsTotal; i++) if (!im->open[i] && im->alpha[i]) { writeAlpha = 1; break; }
	}
	int bpp = writeAlpha ? 4 : 3;

	std::vector<u8> raw((size_t)im->sx * im->sy * bpp);
	u8 *p = &raw[0];
	for (int i = 0; i < im->sx * im->sy; i++) {
		int c = im->px[i];
		int tc = color_to_tc(im, c);
		*p++ = TC_R(tc); *p++ = TC_G(tc); *p++ = TC_B(tc);
		if (writeAlpha) {
			int a = TC_A(tc);
			if (!im->saveAlpha && im->trueColor) a = 0;			// only the transparent colour counts
			int o = (a == GD_ALPHAMAX) ? 0 : 255 - (a << 1);
			if (c == im->transparent) o = 0;
			*p++ = o;
		}
	}

	spng_ctx *ctx = spng_ctx_new(SPNG_CTX_ENCODER);
	if (!ctx) { *err = "out of memory"; return 0; }
	spng_set_option(ctx, SPNG_ENCODE_TO_BUFFER, 1);
	if (level >= 0 && level <= 9) spng_set_option(ctx, SPNG_IMG_COMPRESSION_LEVEL, level);

	struct spng_ihdr ihdr;
	memset(&ihdr, 0, sizeof(ihdr));
	ihdr.width = im->sx;
	ihdr.height = im->sy;
	ihdr.bit_depth = 8;
	ihdr.color_type = writeAlpha ? SPNG_COLOR_TYPE_TRUECOLOR_ALPHA : SPNG_COLOR_TYPE_TRUECOLOR;
	spng_set_ihdr(ctx, &ihdr);

	int ret = spng_encode_image(ctx, &raw[0], raw.size(), SPNG_FMT_PNG, SPNG_ENCODE_FINALIZE);
	if (ret) {
		*err = spng_strerror(ret);
		spng_ctx_free(ctx);
		return 0;
	}
	size_t pngLen = 0;
	void *png = spng_get_png_buffer(ctx, &pngLen, &ret);
	spng_ctx_free(ctx);
	if (!png) { *err = spng_strerror(ret); return 0; }
	out.assign((u8*)png, (u8*)png + pngLen);
	free(png);
	return 1;
}


// GIF decoder (first frame, like libgd)

static gdImg *img_from_gif(lua_State *L, const u8 *d, size_t len, const char **err)
{
	*err = "not a GIF file or corrupt GIF";
	if (len < 13 || memcmp(d, "GIF8", 4) != 0) return NULL;

	int sw = d[6] | (d[7] << 8);
	int sh = d[8] | (d[9] << 8);
	int flags = d[10];
	size_t pos = 13;

	u8 gct[256 * 3];
	int gctSize = 0;
	if (flags & 0x80) {
		gctSize = 2 << (flags & 7);
		if (pos + gctSize * 3 > len) return NULL;
		memcpy(gct, d + pos, gctSize * 3);
		pos += gctSize * 3;
	}

	int transIndex = -1;
	while (pos < len) {
		u8 block = d[pos++];
		if (block == 0x3b) break;					// trailer
		if (block == 0x21) {						// extension
			if (pos >= len) return NULL;
			u8 label = d[pos++];
			if (label == 0xf9 && pos + 5 < len && d[pos] == 4) {
				if (d[pos + 1] & 1) transIndex = d[pos + 4];
			}
			while (pos < len && d[pos]) pos += d[pos] + 1;
			pos++;
			continue;
		}
		if (block != 0x2c || pos + 9 > len) return NULL;

		int left = d[pos] | (d[pos + 1] << 8);
		int top  = d[pos + 2] | (d[pos + 3] << 8);
		int fw   = d[pos + 4] | (d[pos + 5] << 8);
		int fh   = d[pos + 6] | (d[pos + 7] << 8);
		int iflags = d[pos + 8];
		pos += 9;

		const u8 *pal = gct;
		int palSize = gctSize;
		u8 lct[256 * 3];
		if (iflags & 0x80) {
			palSize = 2 << (iflags & 7);
			if (pos + palSize * 3 > len) return NULL;
			memcpy(lct, d + pos, palSize * 3);
			pal = lct;
			pos += palSize * 3;
		}
		if (sw == 0 || sh == 0) { sw = left + fw; sh = top + fh; }
		if (sw <= 0 || sh <= 0 || sw > GD_MAXDIM || sh > GD_MAXDIM) return NULL;

		// gather LZW data
		if (pos >= len) return NULL;
		int minCode = d[pos++];
		if (minCode < 2 || minCode > 11) return NULL;
		std::vector<u8> data;
		while (pos < len && d[pos]) {
			int n = d[pos++];
			if (pos + n > len) n = (int)(len - pos);
			data.insert(data.end(), d + pos, d + pos + n);
			pos += n;
		}

		// decode
		std::vector<u8> idx((size_t)fw * fh, transIndex >= 0 ? transIndex : 0);
		static unsigned short prefix[4096];
		static u8 suffix[4096], stack[4097];
		int clear = 1 << minCode, eoi = clear + 1;
		int codeSize = minCode + 1, next = eoi + 1, old = -1, first = 0;
		for (int i = 0; i < clear; i++) { prefix[i] = 0; suffix[i] = i; }
		size_t bitPos = 0, nBits = data.size() * 8, outPos = 0, total = idx.size();

		while (outPos < total && bitPos + codeSize <= nBits) {
			int code = 0;
			for (int b = 0; b < codeSize; b++, bitPos++)
				code |= ((data[bitPos >> 3] >> (bitPos & 7)) & 1) << b;
			if (code == clear) { codeSize = minCode + 1; next = eoi + 1; old = -1; continue; }
			if (code == eoi) break;
			if (old < 0) {
				if (code >= clear) break;
				idx[outPos++] = (u8)code;
				old = first = code;
				continue;
			}
			int in = code, sp = 0;
			if (code >= next) {
				if (code > next) break;
				stack[sp++] = (u8)first;
				code = old;
			}
			while (code >= clear && sp < 4096) { stack[sp++] = suffix[code]; code = prefix[code]; }
			first = suffix[code];
			stack[sp++] = (u8)first;
			if (next < 4096) {
				prefix[next] = (unsigned short)old;
				suffix[next] = (u8)first;
				next++;
				if (next == (1 << codeSize) && codeSize < 12) codeSize++;
			}
			old = in;
			while (sp > 0 && outPos < total) idx[outPos++] = stack[--sp];
		}

		gdImg *im = img_push(L, sw, sh, 0);
		im->colorsTotal = palSize;
		for (int i = 0; i < palSize; i++) {
			im->red[i] = pal[i * 3]; im->green[i] = pal[i * 3 + 1]; im->blue[i] = pal[i * 3 + 2];
			im->open[i] = 0;
		}
		if (transIndex >= 0 && transIndex < GD_MAXCOLORS) {
			im->transparent = transIndex;
			if (transIndex >= im->colorsTotal) im->colorsTotal = transIndex + 1;
			im->open[transIndex] = 0;
		}
		int bg = (transIndex >= 0) ? transIndex : 0;
		for (int i = 0; i < sw * sh; i++) im->px[i] = bg;

		// place frame, de-interlacing if needed
		static const int istart[4] = { 0, 4, 2, 1 }, istep[4] = { 8, 8, 4, 2 };
		int srcRow = 0;
		for (int pass = 0; pass < ((iflags & 0x40) ? 4 : 1); pass++) {
			int y0 = (iflags & 0x40) ? istart[pass] : 0;
			int ys = (iflags & 0x40) ? istep[pass] : 1;
			for (int y = y0; y < fh; y += ys, srcRow++) {
				for (int x = 0; x < fw; x++) {
					int dx = left + x, dy = top + y;
					if (dx < sw && dy < sh) im->px[dy * sw + dx] = idx[(size_t)srcRow * fw + x];
				}
			}
		}
		return im;
	}
	return NULL;
}


// baseline JPEG decoder (huffman, 8-bit, 1 or 3 components, any sampling)

namespace {

static const u8 jpgZigzag[64] = {
	 0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

struct JpgHuff {
	int present;
	u8 vals[256];
	int maxcode[18], valptr[17], mincode[17];
};

struct JpgComp {
	int id, h, v, tq, td, ta;
	int bw, bh;					// size in blocks (padded to MCU)
	std::vector<u8> plane;		// bw*8 x bh*8
	int pred;
};

struct JpgDec {
	const u8 *d;
	size_t len, pos;
	unsigned int bitbuf;
	int bitcnt;
	int hitMarker;
	unsigned short qt[4][64];
	JpgHuff dc[4], ac[4];
	JpgComp comp[3];
	int ncomp, width, height, hmax, vmax, mcux, mcuy, restart;
	float cosTab[8][8];
	const char *err;

	int fill()
	{
		while (bitcnt <= 24) {
			int byte = 0;
			if (!hitMarker && pos < len) {
				byte = d[pos];
				if (byte == 0xff) {
					int nxt = (pos + 1 < len) ? d[pos + 1] : 0xd9;
					if (nxt == 0x00) { pos += 2; }
					else if (nxt == 0xff) { pos++; continue; }	// fill byte
					else { hitMarker = 1; byte = 0; }
				} else {
					pos++;
				}
			}
			bitbuf |= (unsigned)byte << (24 - bitcnt);
			bitcnt += 8;
		}
		return 1;
	}

	int bit()
	{
		if (bitcnt == 0) fill();
		int b = (bitbuf >> 31) & 1;
		bitbuf <<= 1;
		bitcnt--;
		return b;
	}

	int bits(int n)
	{
		int v = 0;
		while (n--) v = (v << 1) | bit();
		return v;
	}

	static int extend(int v, int n) { return (n && v < (1 << (n - 1))) ? v - (1 << n) + 1 : v; }

	int decodeHuff(const JpgHuff &t)
	{
		int code = 0;
		for (int l = 1; l <= 16; l++) {
			code = (code << 1) | bit();
			if (code <= t.maxcode[l]) return t.vals[t.valptr[l] + code - t.mincode[l]];
		}
		return -1;
	}

	void resetBits()
	{
		bitbuf = 0;
		bitcnt = 0;
		hitMarker = 0;
	}

	int decodeBlock(JpgComp &c, int bx, int by)
	{
		int coef[64];
		memset(coef, 0, sizeof(coef));
		const unsigned short *q = qt[c.tq];

		int t = decodeHuff(dc[c.td]);
		if (t < 0 || t > 16) { err = "corrupt JPEG data"; return 0; }
		int diff = t ? extend(bits(t), t) : 0;
		c.pred += diff;
		coef[0] = c.pred * q[0];

		for (int k = 1; k < 64; ) {
			int rs = decodeHuff(ac[c.ta]);
			if (rs < 0) { err = "corrupt JPEG data"; return 0; }
			int r = rs >> 4, s = rs & 15;
			if (s == 0) {
				if (r != 15) break;
				k += 16;
				continue;
			}
			k += r;
			if (k > 63) break;
			coef[jpgZigzag[k]] = extend(bits(s), s) * q[k];
			k++;
		}

		// separable float IDCT
		float tmp[64];
		for (int y = 0; y < 8; y++) {
			for (int x = 0; x < 8; x++) {
				float s = 0;
				for (int u = 0; u < 8; u++) s += cosTab[x][u] * coef[y * 8 + u];
				tmp[y * 8 + x] = s;
			}
		}
		u8 *dst = &c.plane[(size_t)by * 8 * (c.bw * 8) + bx * 8];
		int stride = c.bw * 8;
		for (int x = 0; x < 8; x++) {
			for (int y = 0; y < 8; y++) {
				float s = 0;
				for (int v = 0; v < 8; v++) s += cosTab[y][v] * tmp[v * 8 + x];
				int val = (int)floorf(s / 4.0f + 128.5f);
				dst[y * stride + x] = (u8)(val < 0 ? 0 : (val > 255 ? 255 : val));
			}
		}
		return 1;
	}

	int handleRestart()
	{
		resetBits();
		while (pos + 1 < len && !(d[pos] == 0xff && d[pos + 1] >= 0xd0 && d[pos + 1] <= 0xd7)) pos++;
		if (pos + 1 < len) pos += 2;
		for (int i = 0; i < ncomp; i++) comp[i].pred = 0;
		return 1;
	}

	int decodeScan(int ns, JpgComp **sc)
	{
		resetBits();
		for (int i = 0; i < ns; i++) sc[i]->pred = 0;
		int count = 0;

		if (ns == 1) {
			JpgComp &c = *sc[0];
			int bw = (((width * c.h + hmax - 1) / hmax) + 7) / 8;
			int bh = (((height * c.v + vmax - 1) / vmax) + 7) / 8;
			for (int by = 0; by < bh; by++) {
				for (int bx = 0; bx < bw; bx++) {
					if (restart && count && (count % restart) == 0) handleRestart();
					if (!decodeBlock(c, bx, by)) return 0;
					count++;
				}
			}
		} else {
			for (int my = 0; my < mcuy; my++) {
				for (int mx = 0; mx < mcux; mx++) {
					if (restart && count && (count % restart) == 0) handleRestart();
					for (int i = 0; i < ns; i++) {
						JpgComp &c = *sc[i];
						for (int v = 0; v < c.v; v++)
							for (int h = 0; h < c.h; h++)
								if (!decodeBlock(c, mx * c.h + h, my * c.v + v)) return 0;
					}
					count++;
				}
			}
		}
		// move to the next marker
		while (pos + 1 < len && !(d[pos] == 0xff && d[pos + 1] != 0x00 && !(d[pos + 1] >= 0xd0 && d[pos + 1] <= 0xd7))) pos++;
		return 1;
	}

	int run()
	{
		for (int x = 0; x < 8; x++)
			for (int u = 0; u < 8; u++)
				cosTab[x][u] = (u ? 1.0f : (float)M_SQRT1_2) * (float)cos((2 * x + 1) * u * M_PI / 16.0);

		err = "not a JPEG file or corrupt JPEG";
		if (len < 4 || d[0] != 0xff || d[1] != 0xd8) return 0;
		pos = 2;
		ncomp = 0;
		restart = 0;
		int gotFrame = 0, gotScan = 0;
		memset(dc, 0, sizeof(dc));
		memset(ac, 0, sizeof(ac));

		while (pos + 4 <= len) {
			if (d[pos] != 0xff) { pos++; continue; }
			int m = d[pos + 1];
			pos += 2;
			if (m == 0xff || m == 0x00 || m == 0x01 || (m >= 0xd0 && m <= 0xd7)) { if (m == 0xff) pos--; continue; }
			if (m == 0xd9) break;
			if (pos + 2 > len) return 0;
			int seglen = get16(d + pos);
			size_t segEnd = pos + seglen;
			if (seglen < 2 || segEnd > len) return 0;
			const u8 *s = d + pos + 2;

			if (m == 0xc0 || m == 0xc1) {
				if (s[0] != 8) { err = "only 8-bit JPEG is supported"; return 0; }
				height = get16(s + 1);
				width = get16(s + 3);
				ncomp = s[5];
				if (width <= 0 || height <= 0 || width > GD_MAXDIM || height > GD_MAXDIM) { err = "bad JPEG size"; return 0; }
				if (ncomp != 1 && ncomp != 3) { err = "only greyscale and YCbCr JPEG is supported"; return 0; }
				hmax = vmax = 1;
				for (int i = 0; i < ncomp; i++) {
					comp[i].id = s[6 + i * 3];
					comp[i].h = s[7 + i * 3] >> 4;
					comp[i].v = s[7 + i * 3] & 15;
					comp[i].tq = s[8 + i * 3] & 3;
					if (comp[i].h < 1 || comp[i].h > 4 || comp[i].v < 1 || comp[i].v > 4) return 0;
					hmax = std::max(hmax, comp[i].h);
					vmax = std::max(vmax, comp[i].v);
				}
				if (ncomp == 1) hmax = vmax = comp[0].h = comp[0].v = 1;
				mcux = (width + 8 * hmax - 1) / (8 * hmax);
				mcuy = (height + 8 * vmax - 1) / (8 * vmax);
				for (int i = 0; i < ncomp; i++) {
					comp[i].bw = mcux * comp[i].h;
					comp[i].bh = mcuy * comp[i].v;
					comp[i].plane.assign((size_t)comp[i].bw * 8 * comp[i].bh * 8, 0);
				}
				gotFrame = 1;
			} else if (m == 0xc2 || m == 0xc6 || m == 0xca || m == 0xce) {
				err = "progressive JPEG is not supported by the built-in gd (re-save as baseline)";
				return 0;
			} else if ((m >= 0xc3 && m <= 0xcf) && m != 0xc4 && m != 0xc8 && m != 0xcc) {
				err = "lossless/arithmetic JPEG is not supported";
				return 0;
			} else if (m == 0xc4) {
				const u8 *p = s;
				while (p < d + segEnd) {
					int tc = p[0] >> 4, th = p[0] & 3;
					JpgHuff &t = tc ? ac[th] : dc[th];
					int counts[17], total = 0;
					for (int i = 1; i <= 16; i++) { counts[i] = p[i]; total += counts[i]; }
					if (total > 256 || p + 17 + total > d + segEnd) return 0;
					memcpy(t.vals, p + 17, total);
					int code = 0, k = 0;
					for (int l = 1; l <= 16; l++) {
						t.valptr[l] = k;
						t.mincode[l] = code;
						code += counts[l];
						k += counts[l];
						t.maxcode[l] = counts[l] ? code - 1 : -1;
						code <<= 1;
					}
					t.present = 1;
					p += 17 + total;
				}
			} else if (m == 0xdb) {
				const u8 *p = s;
				while (p < d + segEnd) {
					int pq = p[0] >> 4, tq = p[0] & 3;
					p++;
					for (int i = 0; i < 64; i++) {
						qt[tq][i] = pq ? get16(p + i * 2) : p[i];
					}
					p += pq ? 128 : 64;
				}
			} else if (m == 0xdd) {
				restart = get16(s);
			} else if (m == 0xda) {
				if (!gotFrame) return 0;
				int ns = s[0];
				if (ns < 1 || ns > ncomp) return 0;
				JpgComp *sc[3];
				for (int i = 0; i < ns; i++) {
					int id = s[1 + i * 2], tables = s[2 + i * 2];
					sc[i] = NULL;
					for (int j = 0; j < ncomp; j++) if (comp[j].id == id) sc[i] = &comp[j];
					if (!sc[i]) return 0;
					sc[i]->td = tables >> 4 & 3;
					sc[i]->ta = tables & 3;
					if (!dc[sc[i]->td].present || !ac[sc[i]->ta].present) return 0;
				}
				pos = segEnd;
				if (!decodeScan(ns, sc)) return 0;
				gotScan = 1;
				continue;
			}
			pos = segEnd;
		}
		if (!gotScan) return 0;
		return 1;
	}
};

} // namespace

static gdImg *img_from_jpeg(lua_State *L, const u8 *d, size_t len, const char **err)
{
	JpgDec *j = new JpgDec();
	j->d = d;
	j->len = len;
	if (!j->run()) {
		*err = j->err;
		delete j;
		return NULL;
	}

	// build the image inside a protected-ish section: img_push can longjmp on OOM,
	// so make sure the decoder is freed first by copying what we need
	int w = j->width, h = j->height, nc = j->ncomp;
	int hs[3], vs[3], strides[3];
	std::vector<u8> planes[3];
	for (int i = 0; i < nc; i++) {
		hs[i] = j->comp[i].h; vs[i] = j->comp[i].v; strides[i] = j->comp[i].bw * 8;
		planes[i].swap(j->comp[i].plane);
	}
	int hmax = j->hmax, vmax = j->vmax;
	delete j;

	// sample a component plane at full-image pixel (x,y), using centred bilinear
	// upsampling for subsampled planes (same result as libjpeg's "fancy upsampling")
	struct Sampler {
		static float at(const std::vector<u8> &pl, int stride, int cw, int ch, int sh, int sv, int hmax, int vmax, int x, int y)
		{
			if (sh == hmax && sv == vmax) return pl[(size_t)y * stride + x];
			float fx = (x + 0.5f) * sh / hmax - 0.5f;
			float fy = (y + 0.5f) * sv / vmax - 0.5f;
			int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
			float ax = fx - x0, ay = fy - y0;
			int x1 = x0 + 1, y1 = y0 + 1;
			x0 = std::max(0, std::min(cw - 1, x0)); x1 = std::max(0, std::min(cw - 1, x1));
			y0 = std::max(0, std::min(ch - 1, y0)); y1 = std::max(0, std::min(ch - 1, y1));
			float top = pl[(size_t)y0 * stride + x0] * (1 - ax) + pl[(size_t)y0 * stride + x1] * ax;
			float bot = pl[(size_t)y1 * stride + x0] * (1 - ax) + pl[(size_t)y1 * stride + x1] * ax;
			return top * (1 - ay) + bot * ay;
		}
	};
	int cws[3], chs[3];
	for (int i = 0; i < nc; i++) {
		cws[i] = (w * hs[i] + hmax - 1) / hmax;		// real (unpadded) component size
		chs[i] = (h * vs[i] + vmax - 1) / vmax;
	}

	gdImg *im = img_push(L, w, h, 1);
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			int r, g, b;
			if (nc == 1) {
				r = g = b = planes[0][(size_t)y * strides[0] + x];
			} else {
				float Y  = Sampler::at(planes[0], strides[0], cws[0], chs[0], hs[0], vs[0], hmax, vmax, x, y);
				float Cb = Sampler::at(planes[1], strides[1], cws[1], chs[1], hs[1], vs[1], hmax, vmax, x, y) - 128.0f;
				float Cr = Sampler::at(planes[2], strides[2], cws[2], chs[2], hs[2], vs[2], hmax, vmax, x, y) - 128.0f;
				r = (int)floorf(Y + 1.402f * Cr + 0.5f);
				g = (int)floorf(Y - 0.344136f * Cb - 0.714136f * Cr + 0.5f);
				b = (int)floorf(Y + 1.772f * Cb + 0.5f);
				r = r < 0 ? 0 : (r > 255 ? 255 : r);
				g = g < 0 ? 0 : (g > 255 ? 255 : g);
				b = b < 0 ? 0 : (b > 255 ? 255 : b);
			}
			im->px[y * w + x] = TC(r, g, b, 0);
		}
	}
	return im;
}


// file helpers

static int read_file(const char *name, std::vector<u8> &out)
{
	FILE *f = fopen(name, "rb");
	if (!f) return 0;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) { fclose(f); return 0; }
	out.resize((size_t)n);
	size_t got = n ? fread(&out[0], 1, (size_t)n, f) : 0;
	fclose(f);
	return got == (size_t)n;
}

static int write_file(const char *name, const std::vector<u8> &data)
{
	FILE *f = fopen(name, "wb");
	if (!f) return 0;
	size_t put = data.empty() ? 0 : fwrite(&data[0], 1, data.size(), f);
	fclose(f);
	return put == data.size();
}

typedef gdImg *(*DecodeFn)(lua_State*, const u8*, size_t, const char**);

static gdImg *decode_gd(lua_State *L, const u8 *d, size_t len, const char **err)
{
	gdImg *im = img_from_gd(L, d, len);
	if (!im) *err = "not a gd image or corrupt gd data";
	return im;
}

// lua-gd returns nil on failure; we also return an error message as 2nd value
static int create_from_file(lua_State *L, DecodeFn fn)
{
	const char *name = luaL_checkstring(L, 1);
	std::vector<u8> data;
	if (!read_file(name, data) || data.empty()) {
		lua_pushnil(L);
		lua_pushfstring(L, "cannot open '%s'", name);
		return 2;
	}
	const char *err = "decode error";
	if (!fn(L, &data[0], data.size(), &err)) {
		lua_pushnil(L);
		lua_pushfstring(L, "%s: %s", name, err);
		return 2;
	}
	return 1;
}

static int create_from_str(lua_State *L, DecodeFn fn)
{
	size_t len;
	const char *s = luaL_checklstring(L, 1, &len);
	const char *err = "decode error";
	if (!len || !fn(L, (const u8*)s, len, &err)) {
		lua_pushnil(L);
		lua_pushstring(L, err);
		return 2;
	}
	return 1;
}


// module functions: creation

static int gd_create(lua_State *L)
{
	img_push(L, luaL_checkint(L, 1), luaL_checkint(L, 2), 0);
	return 1;
}

static int gd_createTrueColor(lua_State *L)
{
	img_push(L, luaL_checkint(L, 1), luaL_checkint(L, 2), 1);
	return 1;
}

static int gd_createFromPng(lua_State *L)     { return create_from_file(L, img_from_png); }
static int gd_createFromPngStr(lua_State *L)  { return create_from_str(L, img_from_png); }
static int gd_createFromGif(lua_State *L)     { return create_from_file(L, img_from_gif); }
static int gd_createFromGifStr(lua_State *L)  { return create_from_str(L, img_from_gif); }
static int gd_createFromJpeg(lua_State *L)    { return create_from_file(L, img_from_jpeg); }
static int gd_createFromJpegStr(lua_State *L) { return create_from_str(L, img_from_jpeg); }
static int gd_createFromGd(lua_State *L)      { return create_from_file(L, decode_gd); }
static int gd_createFromGdStr(lua_State *L)   { return create_from_str(L, decode_gd); }

static int gd_trueColor(lua_State *L)
{
	lua_pushinteger(L, TC(luaL_checkint(L, 1) & 0xff, luaL_checkint(L, 2) & 0xff, luaL_checkint(L, 3) & 0xff, 0));
	return 1;
}

static int gd_trueColorAlpha(lua_State *L)
{
	lua_pushinteger(L, TC(luaL_checkint(L, 1) & 0xff, luaL_checkint(L, 2) & 0xff, luaL_checkint(L, 3) & 0xff, luaL_checkint(L, 4) & 0x7f));
	return 1;
}


// methods: info / colours

static int m_sizeX(lua_State *L)  { lua_pushinteger(L, img_check(L, 1)->sx); return 1; }
static int m_sizeY(lua_State *L)  { lua_pushinteger(L, img_check(L, 1)->sy); return 1; }
static int m_sizeXY(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	lua_pushinteger(L, im->sx);
	lua_pushinteger(L, im->sy);
	return 2;
}
static int m_isTrueColor(lua_State *L) { lua_pushboolean(L, img_check(L, 1)->trueColor); return 1; }

static int clamp8(int v)  { return v < 0 ? 0 : (v > 255 ? 255 : v); }
static int clamp7(int v)  { return v < 0 ? 0 : (v > 127 ? 127 : v); }

enum { CA_ALLOC, CA_CLOSEST, CA_EXACT, CA_RESOLVE };

static int color_op(lua_State *L, int op, int withAlpha)
{
	gdImg *im = img_check(L, 1);
	int r = clamp8(luaL_checkint(L, 2)), g = clamp8(luaL_checkint(L, 3)), b = clamp8(luaL_checkint(L, 4));
	int a = withAlpha ? clamp7(luaL_checkint(L, 5)) : 0;
	int c;
	if (im->trueColor) {
		c = TC(r, g, b, a);
	} else {
		switch (op) {
			case CA_ALLOC:   c = pal_allocate(im, r, g, b, a); break;
			case CA_CLOSEST: c = pal_closest(im, r, g, b, a); break;
			case CA_EXACT:   c = pal_exact(im, r, g, b, a); break;
			default:         c = pal_resolve(im, r, g, b, a); break;
		}
	}
	if (c < 0) lua_pushnil(L);			// lua-gd returns nil when there is no colour
	else lua_pushinteger(L, c);
	return 1;
}

static int m_colorAllocate(lua_State *L)       { return color_op(L, CA_ALLOC, 0); }
static int m_colorAllocateAlpha(lua_State *L)  { return color_op(L, CA_ALLOC, 1); }
static int m_colorClosest(lua_State *L)        { return color_op(L, CA_CLOSEST, 0); }
static int m_colorClosestAlpha(lua_State *L)   { return color_op(L, CA_CLOSEST, 1); }
static int m_colorExact(lua_State *L)          { return color_op(L, CA_EXACT, 0); }
static int m_colorExactAlpha(lua_State *L)     { return color_op(L, CA_EXACT, 1); }
static int m_colorResolve(lua_State *L)        { return color_op(L, CA_RESOLVE, 0); }
static int m_colorResolveAlpha(lua_State *L)   { return color_op(L, CA_RESOLVE, 1); }

static int m_colorDeallocate(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int c = luaL_checkint(L, 2);
	if (!im->trueColor && c >= 0 && c < im->colorsTotal) im->open[c] = 1;
	return 0;
}

static int m_colorTransparent(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	im->transparent = lua_isnoneornil(L, 2) ? -1 : luaL_checkint(L, 2);
	return 0;
}

static int m_getTransparent(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	if (im->transparent < 0) lua_pushnil(L);
	else lua_pushinteger(L, im->transparent);
	return 1;
}

static int m_colorsTotal(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	if (im->trueColor) lua_pushnil(L);
	else lua_pushinteger(L, im->colorsTotal);
	return 1;
}

static int m_red(lua_State *L)   { gdImg *im = img_check(L, 1); lua_pushinteger(L, TC_R(color_to_tc(im, luaL_checkint(L, 2)))); return 1; }
static int m_green(lua_State *L) { gdImg *im = img_check(L, 1); lua_pushinteger(L, TC_G(color_to_tc(im, luaL_checkint(L, 2)))); return 1; }
static int m_blue(lua_State *L)  { gdImg *im = img_check(L, 1); lua_pushinteger(L, TC_B(color_to_tc(im, luaL_checkint(L, 2)))); return 1; }
static int m_alpha(lua_State *L) { gdImg *im = img_check(L, 1); lua_pushinteger(L, TC_A(color_to_tc(im, luaL_checkint(L, 2)))); return 1; }

static int m_alphaBlending(lua_State *L) { img_check(L, 1)->alphaBlending = lua_toboolean(L, 2); return 0; }
static int m_saveAlpha(lua_State *L)     { img_check(L, 1)->saveAlpha = lua_toboolean(L, 2); return 0; }
static int m_setThickness(lua_State *L)  { img_check(L, 1)->thickness = std::max(1, (int)luaL_checkint(L, 2)); return 0; }

static int m_setClip(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int x1 = luaL_checkint(L, 2), y1 = luaL_checkint(L, 3), x2 = luaL_checkint(L, 4), y2 = luaL_checkint(L, 5);
	if (x1 > x2) std::swap(x1, x2);
	if (y1 > y2) std::swap(y1, y2);
	im->cx1 = std::max(0, x1); im->cy1 = std::max(0, y1);
	im->cx2 = std::min(im->sx - 1, x2); im->cy2 = std::min(im->sy - 1, y2);
	return 0;
}

static int m_getClip(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	lua_pushinteger(L, im->cx1); lua_pushinteger(L, im->cy1);
	lua_pushinteger(L, im->cx2); lua_pushinteger(L, im->cy2);
	return 4;
}

static int m_boundsSafe(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int x = luaL_checkint(L, 2), y = luaL_checkint(L, 3);
	lua_pushboolean(L, x >= im->cx1 && x <= im->cx2 && y >= im->cy1 && y <= im->cy2);
	return 1;
}


// methods: drawing

static int m_getPixel(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int x = luaL_checkint(L, 2), y = luaL_checkint(L, 3);
	lua_pushinteger(L, in_bounds(im, x, y) ? im->px[y * im->sx + x] : 0);
	return 1;
}

static int m_setPixel(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	set_pixel(im, luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4));
	return 0;
}

static int m_line(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	draw_line(im, luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), 0);
	return 0;
}

static int m_dashedLine(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	draw_line(im, luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6), 1);
	return 0;
}

static int m_rectangle(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int x1 = luaL_checkint(L, 2), y1 = luaL_checkint(L, 3), x2 = luaL_checkint(L, 4), y2 = luaL_checkint(L, 5), c = luaL_checkint(L, 6);
	if (x1 > x2) std::swap(x1, x2);
	if (y1 > y2) std::swap(y1, y2);
	if (im->thickness <= 1) {
		// draw each pixel once so translucent colours don't double up at the corners
		hline(im, x1, x2, y1, c);
		if (y2 != y1) hline(im, x1, x2, y2, c);
		for (int y = y1 + 1; y < y2; y++) {
			set_pixel_1(im, x1, y, c);
			if (x2 != x1) set_pixel_1(im, x2, y, c);
		}
	} else {
		draw_line(im, x1, y1, x2, y1, c, 0);
		draw_line(im, x1, y2, x2, y2, c, 0);
		draw_line(im, x1, y1, x1, y2, c, 0);
		draw_line(im, x2, y1, x2, y2, c, 0);
	}
	return 0;
}

static int m_filledRectangle(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int x1 = luaL_checkint(L, 2), y1 = luaL_checkint(L, 3), x2 = luaL_checkint(L, 4), y2 = luaL_checkint(L, 5), c = luaL_checkint(L, 6);
	if (x1 > x2) std::swap(x1, x2);
	if (y1 > y2) std::swap(y1, y2);
	x1 = std::max(x1, im->cx1); x2 = std::min(x2, im->cx2);
	y1 = std::max(y1, im->cy1); y2 = std::min(y2, im->cy2);
	for (int y = y1; y <= y2; y++) hline(im, x1, x2, y, c);
	return 0;
}

// points can be { {x,y}, {x,y}, ... } (lua-gd style) or { x1,y1, x2,y2, ... }
static void read_points(lua_State *L, int idx, std::vector<gdPt> &pts)
{
	luaL_checktype(L, idx, LUA_TTABLE);
	int n = (int)lua_objlen(L, idx);
	lua_rawgeti(L, idx, 1);
	int nested = lua_istable(L, -1);
	lua_pop(L, 1);
	if (nested) {
		for (int i = 1; i <= n; i++) {
			lua_rawgeti(L, idx, i);
			if (!lua_istable(L, -1)) luaL_error(L, "gd: bad point %d", i);
			lua_rawgeti(L, -1, 1);
			lua_rawgeti(L, -2, 2);
			gdPt p = { (int)lua_tointeger(L, -2), (int)lua_tointeger(L, -1) };
			pts.push_back(p);
			lua_pop(L, 3);
		}
	} else {
		for (int i = 1; i + 1 <= n; i += 2) {
			lua_rawgeti(L, idx, i);
			lua_rawgeti(L, idx, i + 1);
			gdPt p = { (int)lua_tointeger(L, -2), (int)lua_tointeger(L, -1) };
			pts.push_back(p);
			lua_pop(L, 2);
		}
	}
}

static int poly_common(lua_State *L, int mode)
{
	gdImg *im = img_check(L, 1);
	std::vector<gdPt> pts;
	read_points(L, 2, pts);
	int c = luaL_checkint(L, 3);
	if (pts.empty()) return 0;
	if (mode == 2) {
		fill_polygon(im, pts, c);
		return 0;
	}
	for (size_t i = 1; i < pts.size(); i++)
		draw_line(im, pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y, c, 0);
	if (mode == 0 && pts.size() > 2)
		draw_line(im, pts.back().x, pts.back().y, pts[0].x, pts[0].y, c, 0);
	return 0;
}

static int m_polygon(lua_State *L)       { return poly_common(L, 0); }
static int m_openPolygon(lua_State *L)   { return poly_common(L, 1); }
static int m_filledPolygon(lua_State *L) { return poly_common(L, 2); }

static int m_arc(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int cx = luaL_checkint(L, 2), cy = luaL_checkint(L, 3), w = luaL_checkint(L, 4), h = luaL_checkint(L, 5);
	int s = luaL_checkint(L, 6), e = luaL_checkint(L, 7), c = luaL_checkint(L, 8);
	std::vector<gdPt> pts;
	ellipse_points(cx, cy, w, h, s, e, pts);
	for (size_t i = 1; i < pts.size(); i++)
		draw_line(im, pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y, c, 0);
	return 0;
}

static int m_filledArc(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	int cx = luaL_checkint(L, 2), cy = luaL_checkint(L, 3), w = luaL_checkint(L, 4), h = luaL_checkint(L, 5);
	int s = luaL_checkint(L, 6), e = luaL_checkint(L, 7), c = luaL_checkint(L, 8);
	int style = luaL_optint(L, 9, GD_PIE);
	std::vector<gdPt> pts;
	ellipse_points(cx, cy, w, h, s, e, pts);
	if (pts.empty()) return 0;
	gdPt ctr = { cx, cy };

	if (style & GD_CHORD) {
		if (style & GD_NOFILL) {
			draw_line(im, pts.front().x, pts.front().y, pts.back().x, pts.back().y, c, 0);
			if (style & GD_EDGED) {
				draw_line(im, cx, cy, pts.front().x, pts.front().y, c, 0);
				draw_line(im, cx, cy, pts.back().x, pts.back().y, c, 0);
			}
		} else {
			std::vector<gdPt> tri;
			tri.push_back(ctr); tri.push_back(pts.front()); tri.push_back(pts.back());
			fill_polygon(im, tri, c);
		}
	} else {
		if (style & GD_NOFILL) {
			for (size_t i = 1; i < pts.size(); i++)
				draw_line(im, pts[i - 1].x, pts[i - 1].y, pts[i].x, pts[i].y, c, 0);
			if (style & GD_EDGED) {
				draw_line(im, cx, cy, pts.front().x, pts.front().y, c, 0);
				draw_line(im, cx, cy, pts.back().x, pts.back().y, c, 0);
			}
		} else {
			pts.insert(pts.begin(), ctr);
			fill_polygon(im, pts, c);
		}
	}
	return 0;
}

static int m_ellipse(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	draw_ellipse(im, luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6));
	return 0;
}

static int m_filledEllipse(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	draw_filled_ellipse(im, luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), luaL_checkint(L, 5), luaL_checkint(L, 6));
	return 0;
}

static int m_fill(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	flood_fill(im, luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 4), 0, 0);
	return 0;
}

static int m_fillToBorder(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	flood_fill(im, luaL_checkint(L, 2), luaL_checkint(L, 3), luaL_checkint(L, 5), luaL_checkint(L, 4), 1);
	return 0;
}


// methods: copying.  Called as dst:copy(src, ...) or gd.copy(dst, src, ...)

static int m_copy(lua_State *L)
{
	gdImg *dst = img_check(L, 1), *src = img_check(L, 2);
	int dx = luaL_checkint(L, 3), dy = luaL_checkint(L, 4), sx = luaL_checkint(L, 5), sy = luaL_checkint(L, 6);
	int w = luaL_checkint(L, 7), h = luaL_checkint(L, 8);

	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			if (!in_bounds(src, sx + x, sy + y)) continue;
			int c = get_raw(src, sx + x, sy + y);
			if (c == src->transparent) continue;
			set_pixel_1(dst, dx + x, dy + y, tc_to_color(dst, color_to_tc(src, c)));
		}
	}
	return 0;
}

static int m_copyResized(lua_State *L)
{
	gdImg *dst = img_check(L, 1), *src = img_check(L, 2);
	int dx = luaL_checkint(L, 3), dy = luaL_checkint(L, 4), sx = luaL_checkint(L, 5), sy = luaL_checkint(L, 6);
	int dw = luaL_checkint(L, 7), dh = luaL_checkint(L, 8), sw = luaL_checkint(L, 9), sh = luaL_checkint(L, 10);
	if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return 0;

	for (int y = 0; y < dh; y++) {
		int syy = sy + y * sh / dh;
		for (int x = 0; x < dw; x++) {
			int sxx = sx + x * sw / dw;
			if (!in_bounds(src, sxx, syy)) continue;
			int c = get_raw(src, sxx, syy);
			if (c == src->transparent) continue;
			set_pixel_1(dst, dx + x, dy + y, tc_to_color(dst, color_to_tc(src, c)));
		}
	}
	return 0;
}

static int m_copyResampled(lua_State *L)
{
	gdImg *dst = img_check(L, 1), *src = img_check(L, 2);
	int dx = luaL_checkint(L, 3), dy = luaL_checkint(L, 4), sx = luaL_checkint(L, 5), sy = luaL_checkint(L, 6);
	int dw = luaL_checkint(L, 7), dh = luaL_checkint(L, 8), sw = luaL_checkint(L, 9), sh = luaL_checkint(L, 10);
	if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return 0;

	// area-average (box) filter, colour weighted by opacity
	for (int y = 0; y < dh; y++) {
		double sy1 = sy + (double)y * sh / dh, sy2 = sy + (double)(y + 1) * sh / dh;
		for (int x = 0; x < dw; x++) {
			double sx1 = sx + (double)x * sw / dw, sx2 = sx + (double)(x + 1) * sw / dw;
			double rs = 0, gs = 0, bs = 0, as = 0, ws = 0, ow = 0;
			for (int yy = (int)floor(sy1); yy < (int)ceil(sy2); yy++) {
				double wy = std::min((double)yy + 1, sy2) - std::max((double)yy, sy1);
				if (wy <= 0) continue;
				for (int xx = (int)floor(sx1); xx < (int)ceil(sx2); xx++) {
					double wx = std::min((double)xx + 1, sx2) - std::max((double)xx, sx1);
					if (wx <= 0 || !in_bounds(src, xx, yy)) continue;
					double wgt = wx * wy;
					int tc = get_tc(src, xx, yy);
					double op = (GD_ALPHAMAX - TC_A(tc)) / (double)GD_ALPHAMAX;
					rs += TC_R(tc) * wgt * op; gs += TC_G(tc) * wgt * op; bs += TC_B(tc) * wgt * op;
					as += TC_A(tc) * wgt;
					ws += wgt;
					ow += wgt * op;
				}
			}
			if (ws <= 0) continue;
			int a = (int)floor(as / ws + 0.5);
			int r = 0, g = 0, b = 0;
			if (ow > 0) {
				r = clamp8((int)floor(rs / ow + 0.5));
				g = clamp8((int)floor(gs / ow + 0.5));
				b = clamp8((int)floor(bs / ow + 0.5));
			}
			set_pixel_1(dst, dx + x, dy + y, tc_to_color(dst, TC(r, g, b, clamp7(a))));
		}
	}
	return 0;
}

static int copy_merge(lua_State *L, int gray)
{
	gdImg *dst = img_check(L, 1), *src = img_check(L, 2);
	int dx = luaL_checkint(L, 3), dy = luaL_checkint(L, 4), sx = luaL_checkint(L, 5), sy = luaL_checkint(L, 6);
	int w = luaL_checkint(L, 7), h = luaL_checkint(L, 8), pct = luaL_checkint(L, 9);
	pct = std::max(0, std::min(100, pct));

	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			if (!in_bounds(src, sx + x, sy + y) || !in_bounds(dst, dx + x, dy + y)) continue;
			int c = get_raw(src, sx + x, sy + y);
			if (c == src->transparent) continue;
			int s = color_to_tc(src, c);
			int d = get_tc(dst, dx + x, dy + y);
			int dr = TC_R(d), dg = TC_G(d), db = TC_B(d);
			if (gray) {
				int g = (int)floor(0.299 * dr + 0.587 * dg + 0.114 * db + 0.5);
				dr = dr * pct / 100 + g * (100 - pct) / 100;
				dg = dg * pct / 100 + g * (100 - pct) / 100;
				db = db * pct / 100 + g * (100 - pct) / 100;
			}
			int r = (TC_R(s) * pct + dr * (100 - pct)) / 100;
			int g = (TC_G(s) * pct + dg * (100 - pct)) / 100;
			int b = (TC_B(s) * pct + db * (100 - pct)) / 100;
			int nc = tc_to_color(dst, TC(r, g, b, TC_A(d)));
			int save = dst->alphaBlending;
			dst->alphaBlending = 0;
			set_pixel_1(dst, dx + x, dy + y, nc);
			dst->alphaBlending = save;
		}
	}
	return 0;
}

static int m_copyMerge(lua_State *L)     { return copy_merge(L, 0); }
static int m_copyMergeGray(lua_State *L) { return copy_merge(L, 1); }


// methods: output

static int m_gdStr(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	std::vector<u8> o;
	img_to_gd(im, o);
	lua_pushlstring(L, (const char*)&o[0], o.size());
	return 1;
}

static int m_gd(lua_State *L)
{
	gdImg *im = img_check(L, 1);
	const char *name = luaL_checkstring(L, 2);
	std::vector<u8> o;
	img_to_gd(im, o);
	lua_pushboolean(L, write_file(name, o));
	return 1;
}

static int png_out(lua_State *L, int toFile, int withLevel)
{
	gdImg *im = img_check(L, 1);
	int argi = 2;
	const char *name = toFile ? luaL_checkstring(L, argi++) : NULL;
	int level = withLevel ? luaL_optint(L, argi, -1) : -1;

	std::vector<u8> png;
	const char *err = "";
	if (!img_to_png(im, level, png, &err)) {
		lua_pushnil(L);
		lua_pushstring(L, err);
		return 2;
	}
	if (toFile) {
		lua_pushboolean(L, write_file(name, png));
		return 1;
	}
	lua_pushlstring(L, (const char*)&png[0], png.size());
	return 1;
}

static int m_png(lua_State *L)      { return png_out(L, 1, 0); }
static int m_pngEx(lua_State *L)    { return png_out(L, 1, 1); }
static int m_pngStr(lua_State *L)   { return png_out(L, 0, 0); }
static int m_pngStrEx(lua_State *L) { return png_out(L, 0, 1); }

static int m_unsupported(lua_State *L)
{
	return luaL_error(L, "gd: '%s' is not supported by FBNeo's built-in gd-sim module (supported output: png, pngStr, gd, gdStr)",
		lua_tostring(L, lua_upvalueindex(1)));
}

static int m_stringFT(lua_State *L)
{
	// lua-gd built without freetype returns nil + message; scripts often check for that
	lua_pushnil(L);
	lua_pushstring(L, "FreeType text is not supported by FBNeo's built-in gd-sim module (use gui.text)");
	return 2;
}


// registration

static const luaL_Reg gd_funcs[] = {
	{ "create",               gd_create },
	{ "createPalette",        gd_create },
	{ "createTrueColor",      gd_createTrueColor },
	{ "createFromPng",        gd_createFromPng },
	{ "createFromPngStr",     gd_createFromPngStr },
	{ "createFromGif",        gd_createFromGif },
	{ "createFromGifStr",     gd_createFromGifStr },
	{ "createFromJpeg",       gd_createFromJpeg },
	{ "createFromJpegStr",    gd_createFromJpegStr },
	{ "createFromGd",         gd_createFromGd },
	{ "createFromGdStr",      gd_createFromGdStr },
	{ "trueColor",            gd_trueColor },
	{ "trueColorAlpha",       gd_trueColorAlpha },

	{ "sizeX",                m_sizeX },
	{ "sizeY",                m_sizeY },
	{ "sizeXY",               m_sizeXY },
	{ "isTrueColor",          m_isTrueColor },

	{ "colorAllocate",        m_colorAllocate },
	{ "colorAllocateAlpha",   m_colorAllocateAlpha },
	{ "colorClosest",         m_colorClosest },
	{ "colorClosestAlpha",    m_colorClosestAlpha },
	{ "colorExact",           m_colorExact },
	{ "colorExactAlpha",      m_colorExactAlpha },
	{ "colorResolve",         m_colorResolve },
	{ "colorResolveAlpha",    m_colorResolveAlpha },
	{ "colorDeallocate",      m_colorDeallocate },
	{ "colorTransparent",     m_colorTransparent },
	{ "getTransparent",       m_getTransparent },
	{ "colorsTotal",          m_colorsTotal },
	{ "red",                  m_red },
	{ "green",                m_green },
	{ "blue",                 m_blue },
	{ "alpha",                m_alpha },

	{ "alphaBlending",        m_alphaBlending },
	{ "saveAlpha",            m_saveAlpha },
	{ "setThickness",         m_setThickness },
	{ "setClip",              m_setClip },
	{ "getClip",              m_getClip },
	{ "boundsSafe",           m_boundsSafe },

	{ "getPixel",             m_getPixel },
	{ "setPixel",             m_setPixel },
	{ "line",                 m_line },
	{ "dashedLine",           m_dashedLine },
	{ "rectangle",            m_rectangle },
	{ "filledRectangle",      m_filledRectangle },
	{ "polygon",              m_polygon },
	{ "openPolygon",          m_openPolygon },
	{ "filledPolygon",        m_filledPolygon },
	{ "arc",                  m_arc },
	{ "filledArc",            m_filledArc },
	{ "ellipse",              m_ellipse },
	{ "filledEllipse",        m_filledEllipse },
	{ "fill",                 m_fill },
	{ "fillToBorder",         m_fillToBorder },

	{ "copy",                 m_copy },
	{ "copyResized",          m_copyResized },
	{ "copyResampled",        m_copyResampled },
	{ "copyMerge",            m_copyMerge },
	{ "copyMergeGray",        m_copyMergeGray },

	{ "gdStr",                m_gdStr },
	{ "gd",                   m_gd },
	{ "png",                  m_png },
	{ "pngEx",                m_pngEx },
	{ "pngStr",               m_pngStr },
	{ "pngStrEx",             m_pngStrEx },
	{ "stringFT",             m_stringFT },
	{ NULL, NULL }
};

static const char *gd_unsupported[] = {
	"jpeg", "jpegStr", "gif", "gifStr", "gd2", "gd2Str", "wbmp",
	"string", "stringUp", "char", "charUp", "stringFTCircle",
	"setBrush", "setTile", "setStyle", "setAntiAliased", "setAntiAliasedDontBlend",
	"copyRotated", "createFromGd2", "createFromXbm", "createFromXpm", "createFromWBMP",
	NULL
};

int luaopen_gd_builtin(lua_State *L)
{
	luaL_newmetatable(L, GD_META);
	int meta = lua_gettop(L);
	lua_pushcfunction(L, img_gc);
	lua_setfield(L, meta, "__gc");
	lua_pushcfunction(L, img_tostring);
	lua_setfield(L, meta, "__tostring");

	luaL_register(L, "gd", gd_funcs);		// sets global 'gd' like lua-gd does
	int lib = lua_gettop(L);

	for (const char **n = gd_unsupported; *n; n++) {
		lua_pushstring(L, *n);
		lua_pushcclosure(L, m_unsupported, 1);
		lua_setfield(L, lib, *n);
	}

	// constants
	lua_pushinteger(L, GD_MAXCOLORS);  lua_setfield(L, lib, "MAX_COLORS");
	lua_pushinteger(L, GD_ALPHAMAX);   lua_setfield(L, lib, "ALPHA_TRANSPARENT");
	lua_pushinteger(L, 0);             lua_setfield(L, lib, "ALPHA_OPAQUE");
	lua_pushinteger(L, GD_PIE);        lua_setfield(L, lib, "PIE");
	lua_pushinteger(L, GD_CHORD);      lua_setfield(L, lib, "CHORD");
	lua_pushinteger(L, GD_NOFILL);     lua_setfield(L, lib, "NOFILL");
	lua_pushinteger(L, GD_EDGED);      lua_setfield(L, lib, "EDGED");
	lua_pushinteger(L, GD_PIE);        lua_setfield(L, lib, "ARC");
	lua_pushstring(L, "FBNeo built-in gd-sim");
	lua_setfield(L, lib, "VERSION");
	lua_pushboolean(L, 1);
	lua_setfield(L, lib, "builtin");

	// image methods are looked up in the module table: im:png(...) == gd.png(im, ...)
	lua_pushvalue(L, lib);
	lua_setfield(L, meta, "__index");

	return 1;
}

// package.loaders entry: only answers for "gd"
static int luagd_loader(lua_State *L)
{
	const char *name = luaL_checkstring(L, 1);
	if (strcmp(name, "gd") == 0) {
		lua_pushcfunction(L, luaopen_gd_builtin);
		return 1;
	}
	lua_pushfstring(L, "\n\tno built-in module '%s'", name);
	return 1;
}

void LuaGD_Register(lua_State *L)
{
	lua_getglobal(L, "package");
	if (lua_istable(L, -1)) {
		lua_getfield(L, -1, "loaders");
		if (lua_istable(L, -1)) {
			int n = (int)lua_objlen(L, -1);
			lua_pushcfunction(L, luagd_loader);
			lua_rawseti(L, -2, n + 1);		// last: a real gd.dll on package.cpath still wins
		}
		lua_pop(L, 1);
	}
	lua_pop(L, 1);
}
