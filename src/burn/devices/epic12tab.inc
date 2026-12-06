/* blended blitter function using a per (s_mode, d_mode, s_alpha, d_alpha) result table:
   tab[s * 32 + d] is the blended value of one colour channel */

#if defined(EPIC12_SIMD) && !defined(EPIC12_TAB_SIMD_LOOP)
#define EPIC12_TAB_SIMD_LOOP(SM, DM) \
	while (bmp + 4 <= end) { \
		const v128 p = V_SRC(FLIPX, gfx2); \
		const v128 d = v128_load(bmp); \
		v128 srb = V_RB(p), sg = V_G(p); \
		if (TINT) { \
			srb = v128_min16(v_mul31(srb, trb), v128_set16(0x1f)); \
			sg  = v128_min16(v_mul31(sg, tg), v128_set16(0x1f)); \
		} \
		v128 o = v128_or(V_PEN(blend_simd(srb, V_RB(d), sa, da, SM, DM), blend_simd(sg, V_G(d), sa, da, SM, DM)), v128_and(p, v128_set32(0x20000000))); \
		if (TRANSPARENT) o = v128_sel(v_tbit(p), o, d); \
		v128_store(bmp, o); \
		gfx2 += FLIPX ? -4 : 4; \
		bmp += 4; \
	}
#endif

static void FUNCNAME(BLIT_PARAMS, const UINT8 *tab, INT32 simd)
{
	UINT32* gfx2;
	int y, yf;

#if FLIPX == 1
	src_x += (dimx-1);
#endif

	if (flipy)  {   yf = -1;    src_y += (dimy-1);  }
	else        {   yf = +1;                        }

	int starty = 0;
	const int dst_y_end = dst_y_start+dimy;

	if (dst_y_start < clip->min_y)
		starty = clip->min_y - dst_y_start;

	if (dst_y_end > clip->max_y)
		dimy -= (dst_y_end-1) - clip->max_y;

#if FLIPX == 1
	if ((src_x &0x1fff) < ((src_x-(dimx-1))&0x1fff))
		return;
#else
	if ((src_x &0x1fff) > ((src_x+(dimx-1))&0x1fff))
		return;
#endif

	int startx = 0;
	const int dst_x_end = dst_x_start+dimx;

	if (dst_x_start < clip->min_x)
		startx = clip->min_x - dst_x_start;

	if (dst_x_end > clip->max_x)
		dimx -= (dst_x_end-1) - clip->max_x;

	if (dimy > starty && dimx > startx)
	{
		clip->delay += (dimy - starty)*(dimx - startx);
	}

#if TINT == 1
	const UINT8 *tint_r = epic12_device_colrtable[0] + tint_clr->r;
	const UINT8 *tint_g = epic12_device_colrtable[0] + tint_clr->g;
	const UINT8 *tint_b = epic12_device_colrtable[0] + tint_clr->b;
#endif

	for (y = starty; y < dimy; y++)
	{
		UINT32 *bmp = m_bitmaps + (dst_y_start + y) * 0x2000 + (dst_x_start+startx);

		const int ysrc_index =  ((src_y + yf * y) & 0x0fff) * 0x2000;
		gfx2 = gfx + ysrc_index;

#if FLIPX == 1
		gfx2 += (src_x-startx);
#else
		gfx2 += (src_x+startx);
#endif

		const UINT32* end = bmp+(dimx-startx);

#if defined(EPIC12_SIMD)
		if (simd && V_ROW_OK(FLIPX))
		{
			const INT32 s_mode = (simd - 1) & 7, d_mode = (simd - 1) >> 3;
			const v128 sa = v128_set16(s_alpha);
			const v128 da = v128_set16(d_alpha);
			const v128 trb = v128_set32(tint_clr->b | (tint_clr->r << 16));
			const v128 tg = v128_set32(tint_clr->g);

			// the most used modes get their own loop
			if (s_mode == 0 && d_mode == 0)
				EPIC12_TAB_SIMD_LOOP(0, 0)
			else if (s_mode == 0 && d_mode == 1)
				EPIC12_TAB_SIMD_LOOP(0, 1)
			else
				EPIC12_TAB_SIMD_LOOP(s_mode, d_mode)
		}
#endif

		while (bmp<end)
		{
			const UINT32 pen = *gfx2;

#if TRANSPARENT == 1
			if (pen & 0x20000000)
			{
#endif
				const UINT32 dst = *bmp;
#if TINT == 1
				// colrtable rows are 0x40 wide: entry [s][t] is at s * 0x40 + t
				const UINT32 sr = tint_r[((pen >> 19) & 0x1f) * 0x40];
				const UINT32 sg = tint_g[((pen >> 11) & 0x1f) * 0x40];
				const UINT32 sb = tint_b[((pen >>  3) & 0x1f) * 0x40];
				const UINT32 r = tab[(sr << 5) | ((dst >> 19) & 0x1f)];
				const UINT32 g = tab[(sg << 5) | ((dst >> 11) & 0x1f)];
				const UINT32 b = tab[(sb << 5) | ((dst >>  3) & 0x1f)];
#else
				const UINT32 r = tab[((pen >> 14) & 0x3e0) | ((dst >> 19) & 0x1f)];
				const UINT32 g = tab[((pen >>  6) & 0x3e0) | ((dst >> 11) & 0x1f)];
				const UINT32 b = tab[((pen <<  2) & 0x3e0) | ((dst >>  3) & 0x1f)];
#endif
				*bmp = (r << 19) | (g << 11) | (b << 3) | (pen & 0x20000000);
#if TRANSPARENT == 1
			}
#endif

			bmp++;
#if FLIPX == 1
			gfx2--;
#else
			gfx2++;
#endif
		}
	}
}
