/* blitter function */

static const void FUNCNAME(BLIT_PARAMS)
{
	UINT32* gfx2;
	int y, yf;

#if REALLY_SIMPLE == 0
	colour_t s_clr;
#endif

#if BLENDED == 1
	colour_t d_clr;

#if _SMODE == 2
#if _DMODE != 0
	colour_t clr0;
#endif
#elif _SMODE == 0
#if _DMODE != 0
#if _DMODE != 5
#if _DMODE != 1
	colour_t clr0;
#endif
#endif
#endif
#else
	colour_t clr0;
#endif


#endif

#if REALLY_SIMPLE == 1
#if TRANSPARENT == 1
	UINT32 pen;
#endif
#else
	UINT32 pen;
#endif
	UINT32 *bmp;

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

	// check things are safe to draw (note, if the source would wrap round an edge of the 0x2000*0x1000 vram we don't draw.. not sure what the hw does anyway)
	// ddpdfk triggers this on boss explosions so it needs fixing
#if FLIPX == 1
	if ((src_x &0x1fff) < ((src_x-(dimx-1))&0x1fff))
	{
	//  popmessage("sprite gets clipped off src_x %04x dimx %04x\n", src_x, dimx);
		return;
	}
#else
	if ((src_x &0x1fff) > ((src_x+(dimx-1))&0x1fff))
	{
	//  popmessage("sprite gets clipped off src_x %04x dimx %04x\n", src_x, dimx);
		return;
	}
#endif

	int startx = 0;
	const int dst_x_end = dst_x_start+dimx;

	if (dst_x_start < clip->min_x)
		startx = clip->min_x - dst_x_start;

	if (dst_x_end > clip->max_x)
		dimx -= (dst_x_end-1) - clip->max_x;

// wrong/unsafe slowdown sim
	if (dimy > starty && dimx > startx)
	{
		clip->delay += (dimy - starty)*(dimx - startx);

	}

#if BLENDED == 1
#if _SMODE == 0
#if _DMODE == 0
	const UINT8* salpha_table = epic12_device_colrtable[s_alpha];
	const UINT8* dalpha_table = epic12_device_colrtable[d_alpha];
#endif

#if _DMODE == 5
	const UINT8* salpha_table = epic12_device_colrtable[s_alpha];
#endif
#if _DMODE == 1
	const UINT8* salpha_table = epic12_device_colrtable[s_alpha];
#endif

#endif

#if _SMODE == 2
#if _DMODE == 0

	const UINT8* dalpha_table = epic12_device_colrtable[d_alpha];
#endif
#endif
#endif



	for (y = starty; y < dimy; y++)
	{
		//bmp = &bitmap->pix(dst_y_start + y, dst_x_start+startx);
		bmp = m_bitmaps + (dst_y_start + y) * 0x2000 + (dst_x_start+startx);

		const int ysrc_index =  ((src_y + yf * y) & 0x0fff) * 0x2000;
		gfx2 = gfx + ysrc_index;

		#if FLIPX == 1
			gfx2 += (src_x-startx);
		#else
			gfx2 += (src_x+startx);
		#endif

#if 1
		const UINT32* end = bmp+(dimx-startx);
#else
		// maybe we can do some SSE type optimizations on larger blocks? right now this just results in more code and slower compiling tho.

		const int width = dimx-startx;
		const UINT32* end = bmp+(width);

		if (width<0) return;

		int bigblocks = width>>3;

		while (bigblocks)
		{
			#include "epic12pixel.inc"
			#include "epic12pixel.inc"
			#include "epic12pixel.inc"
			#include "epic12pixel.inc"
			#include "epic12pixel.inc"
			#include "epic12pixel.inc"
			#include "epic12pixel.inc"
			#include "epic12pixel.inc"

			bigblocks--;
		}
#endif
#if REALLY_SIMPLE == 1 && TRANSPARENT == 1 && defined(EPIC12_SIMD)
		if (V_ROW_OK(FLIPX))
		{
			while (bmp + 4 <= end)
			{
				const v128 p = V_SRC(FLIPX, gfx2);
				v128_store(bmp, v128_sel(v_tbit(p), p, v128_load(bmp)));
				gfx2 += FLIPX ? -4 : 4;
				bmp += 4;
			}
		}
#endif
#if REALLY_SIMPLE == 0 && BLENDED == 0 && TINT == 1 && defined(EPIC12_SIMD)
		// tinted, unblended
		if (V_ROW_OK(FLIPX))
		{
			const v128 k31 = v128_set16(0x1f);
			const v128 trb = v128_set32(tint_clr->b | (tint_clr->r << 16));
			const v128 tg = v128_set32(tint_clr->g);
			while (bmp + 4 <= end)
			{
				const v128 p = V_SRC(FLIPX, gfx2);
				const v128 rb = v128_min16(v_mul31(V_RB(p), trb), k31);
				const v128 g = v128_min16(v_mul31(V_G(p), tg), k31);
				v128 o = v128_or(V_PEN(rb, g), v128_and(p, v128_set32(0x20000000)));
#if TRANSPARENT == 1
				o = v128_sel(v_tbit(p), o, v128_load(bmp));
#endif
				v128_store(bmp, o);
				gfx2 += FLIPX ? -4 : 4;
				bmp += 4;
			}
		}
#endif
		while (bmp<end)
		{
			#include "epic12pixel.inc"
		}

	}

//  g_profiler.stop();
}

#undef LOOP_INCREMENTS
