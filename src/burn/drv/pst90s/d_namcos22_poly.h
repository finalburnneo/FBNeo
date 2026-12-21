// FB Neo Namco System 22 / Super System 22 polygon scanline renderer
// Included by d_namcos22.cpp, once per instruction set variant, with these defined:
//   S22_POLY_NAME   name of the function template
//   S22_POLY_ATTR   function attributes (or nothing)
//   S22_POLY_TRUNC  double -> INT32 conversion, truncating like a C cast
//
// Everything called from inside the pixel loop is a macro: gcc does not inline
// normal functions into functions compiled with different target options.

#define RGB_SCALE_CLAMP(r, g, b, sr, sg, sb) do { \
	r = (r * (sr)) >> 8; r = (r < 0) ? 0 : ((r > 255) ? 255 : r); \
	g = (g * (sg)) >> 8; g = (g < 0) ? 0 : ((g > 255) ? 255 : g); \
	b = (b * (sb)) >> 8; b = (b < 0) ? 0 : ((b > 255) ? 255 : b); } while (0)

template <INT32 F, INT32 SS22>
S22_POLY_ATTR static void S22_POLY_NAME(INT32 scanline, const s22_extent *extent, const s22_object *extra)
{
	double z = extent->start[0];
	double u = extent->start[1];
	double v = extent->start[2];
	double i = extent->start[3];
	const double dz = extent->dpdx[0];
	const double du = extent->dpdx[1];
	const double dv = extent->dpdx[2];
	const double di = extent->dpdx[3];
	const INT32 bn = extra->bn * 0x1000;
	const UINT32 *pens = extra->pens;
	const INT32 prioverchar = extra->prioverchar;
	INT32 penmask = 0xff;
	INT32 penshift = 0;
	INT32 pen = 0;

	const INT32 fogfactor = 0xff - extra->fogfactor;
	const INT32 fog_pre_r = extra->fog_r * (256 - fogfactor);
	const INT32 fog_pre_g = extra->fog_g * (256 - fogfactor);
	const INT32 fog_pre_b = extra->fog_b * (256 - fogfactor);

	const INT32 fadefactor = 0xff - extra->fadefactor;
	const INT32 fade_r = extra->fade_r * (256 - fadefactor);
	const INT32 fade_g = extra->fade_g * (256 - fadefactor);
	const INT32 fade_b = extra->fade_b * (256 - fadefactor);

	const INT32 poly_r = extra->poly_r, poly_g = extra->poly_g, poly_b = extra->poly_b;

	const INT32 alphafactor = 0xff - extra->alpha;
	const INT32 alpha_enabled = extra->alpha_enabled;
	const INT32 alpha_pen = (UINT8)poly_alpha_pen;

	// spot light without spotram: text layer palette f pixels 0-e are light levels (0 = fully
	// lit), any other text pixel or none is level f. The text layer is at the native resolution
	const INT32 spot_light = SS22 ? extra->spot_light : 0;
	const UINT8 *spot_txt = DrvTextMap + HiresMapY[scanline] * 640;
	const UINT16 *spot_mix = DrvMixBitmap + HiresMapY[scanline] * 640;

	UINT32 *dest = DrvFrameBuf + scanline * render_w;
	UINT8 *primap = DrvPriMap + scanline * render_w;

	// local copies, the UINT8 primap writes would otherwise force reloading these every pixel
	const UINT8 *texrom = DrvTexROM;
	const UINT16 *texmap = DrvTexMap;
	const UINT8 *texattr = DrvTexAttr;
	const UINT8 *ayx_to_pixel = texture_ayx_to_pixel;

	if (extra->cmode & 4)
	{
		pens += 0xec + ((extra->cmode & 8) << 1);
		penmask = 0x03;
		penshift = 2 * (~extra->cmode & 3);
	}
	else if (extra->cmode & 2)
	{
		pens += 0xe0 + ((extra->cmode & 8) << 1);
		penmask = 0x0f;
		penshift = 4 * (~extra->cmode & 1);
	}

	// two passes per chunk of pixels: texture / perspective first, then colour. Keeping the
	// divides and texture fetches in their own small loop lets them overlap much better
	UINT8 pen_buf[64];
	INT32 shade_buf[64];

	for (INT32 xs = extent->startx; xs < extent->stopx; xs += 64)
	{
		const INT32 count = (extent->stopx - xs < 64) ? (extent->stopx - xs) : 64;

		for (INT32 k = 0; k < count; k++)
		{
			const float ooz = 1.0f / (float)z;

			if (F & PF_TEX)
			{
				const INT32 tx = S22_POLY_TRUNC(u * ooz) & 0xfff;
				const INT32 ty = (S22_POLY_TRUNC(v * ooz) & 0xfff) | bn;
				const INT32 to = ((ty << 4) & 0xfff00) | (tx >> 4);
				pen_buf[k] = texrom[(texmap[to] << 8) | ayx_to_pixel[(texattr[to] << 8) | ((ty << 4) & 0xf0) | (tx & 0xf)]];
			}

			if (F & PF_SHADE)
			{
				shade_buf[k] = S22_POLY_TRUNC(i * ooz) << 2;
			}

			u += du;
			v += dv;
			i += di;
			z += dz;
		}

		for (INT32 k = 0, x = xs; k < count; k++, x++)
		{
			if (F & PF_TEX) pen = pen_buf[k];

			INT32 r, g, b;
			RGB_SPLIT(pens[(pen >> penshift) & penmask], r, g, b);

			// system 22: fog before shading, super system 22: shading before fog
			if ((F & PF_FOG) && !SS22)
			{
				RGB_BLEND_PRE(r, g, b, fog_pre_r, fog_pre_g, fog_pre_b, fogfactor);
			}

			if (F & PF_SHADE)
			{
				INT32 shade = shade_buf[k];
				if (shade < 0) shade = 0;
				r = (r * shade) >> 8; if (r > 255) r = 255;
				g = (g * shade) >> 8; if (g > 255) g = 255;
				b = (b * shade) >> 8; if (b > 255) b = 255;
			}

			if ((F & PF_FOG) && SS22)
			{
				RGB_BLEND_PRE(r, g, b, fog_pre_r, fog_pre_g, fog_pre_b, fogfactor);
			}

			if (SS22 && spot_light > 0)
			{
				const INT32 tx = HiresMapX[x];
				const INT32 level = (spot_txt[tx] && (spot_mix[tx] & 0xf0) == 0xf0) ? (spot_mix[tx] & 0xf) : 0xf;
				const INT32 scale = 0x100 - ((spot_light * (level << 3 | level >> 1)) >> 7);
				r = (r * scale) >> 8;
				g = (g * scale) >> 8;
				b = (b * scale) >> 8;
			}

			if (F & PF_PFADE)
			{
				RGB_SCALE_CLAMP(r, g, b, poly_r, poly_g, poly_b);
			}

			if (F & PF_FADE)
			{
				RGB_BLEND_PRE(r, g, b, fade_r, fade_g, fade_b, fadefactor);
			}

			if (F & PF_ALPHA)
			{
				if (alpha_enabled || pen == alpha_pen)
				{
					INT32 dr, dg, db;
					RGB_SPLIT(dest[x], dr, dg, db);
					RGB_BLEND(r, g, b, dr, dg, db, alphafactor);
				}
			}

			dest[x] = RGB_MAKE(r, g, b);
			primap[x] = (primap[x] & ~1) | prioverchar;
		}
	}
}

#undef RGB_SCALE_CLAMP
