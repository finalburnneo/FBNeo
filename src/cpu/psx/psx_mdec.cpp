// FinalBurn Neo - PlayStation Motion Decoder (MDEC)
// Port of the MAME MDEC emulator.
// license:BSD-3-Clause
// copyright-holders:smf
/*
 * PlayStation Motion Decoder emulator
 *
 * Copyright 2003-2011 smf
 *
 * Thanks to Oliver Galibert for help figuring out IDCT
 *
 */

#include "psx_internal.h"
#include <stdint.h>

#define WORD_XOR_LE(a)		(a)
static inline void mdec_debug(const char *, ...) {}

class psxmdec
{
public:
	void reset();
	void start();
	void cos_precalc() { mdec_cos_precalc(); }
	void dma_write( uint32_t *ram, uint32_t n_address, int32_t n_size );
	void dma_read( uint32_t *ram, uint32_t n_address, int32_t n_size );

	enum { DCTSIZE = 8, DCTSIZE2 = DCTSIZE * DCTSIZE };

	enum { MDEC_COS_PRECALC_BITS = 21 };

	static const uint32_t m_p_n_mdec_zigzag[ DCTSIZE2 ];

	void mdec_cos_precalc();
	void mdec_idct( int32_t *p_n_src, int32_t *p_n_dst );
	uint32_t mdec_unpack( uint32_t *ram, uint32_t n_address );
	uint16_t mdec_clamp_r5( int32_t n_r ) const;
	uint16_t mdec_clamp_g5( int32_t n_g ) const;
	uint16_t mdec_clamp_b5( int32_t n_b ) const;
	uint16_t mdec_clamp8( int32_t n_r ) const;
	void mdec_yuv2_to_rgb15( void );
	void mdec_yuv2_to_rgb24( void );
	void mdec_makergb15( uint32_t n_address, int32_t n_r, int32_t n_g, int32_t n_b, int32_t *p_n_y, uint16_t n_stp );
	void mdec_makergb24( uint32_t n_address, int32_t n_r, int32_t n_g, int32_t n_b, int32_t *p_n_y, uint32_t n_stp );

	uint32_t n_decoded;
	uint32_t n_offset;
	uint16_t p_n_output[ 24 * 16 ];

	int32_t p_n_quantize_y[ DCTSIZE2 ];
	int32_t p_n_quantize_uv[ DCTSIZE2 ];
	int32_t p_n_cos[ DCTSIZE2 ];
	int32_t p_n_cos_precalc[ DCTSIZE2 * DCTSIZE2 ];

	uint32_t n_0_command;
	uint32_t n_0_address;
	uint32_t n_0_size;
	uint32_t n_1_command;
	uint32_t n_1_status;

	uint16_t p_n_clamp8[ 256 * 3 ];
	uint16_t p_n_r5[ 256 * 3 ];
	uint16_t p_n_g5[ 256 * 3 ];
	uint16_t p_n_b5[ 256 * 3 ];

	int32_t m_p_n_unpacked[ DCTSIZE2 * 6 * 2 ];
};

void psxmdec::reset()
{
	n_0_command = 0;
	n_0_address = 0;
	n_0_size = 0;
	n_1_command = 0;
	n_1_status = 0;
	n_offset = 0;
	n_decoded = 0;
}

void psxmdec::start()
{
	for( int n = 0; n < 256; n++ )
	{
		p_n_clamp8[ n ] = 0;
		p_n_clamp8[ n + 256 ] = n;
		p_n_clamp8[ n + 512 ] = 255;

		p_n_r5[ n ] = 0;
		p_n_r5[ n + 256 ] = ( n >> 3 );
		p_n_r5[ n + 512 ] = ( 255 >> 3 );
		p_n_g5[ n ] = 0;
		p_n_g5[ n + 256 ] = ( n >> 3 ) << 5;
		p_n_g5[ n + 512 ] = ( 255 >> 3 ) << 5;
		p_n_b5[ n ] = 0;
		p_n_b5[ n + 256 ] = ( n >> 3 ) << 10;
		p_n_b5[ n + 512 ] = ( 255 >> 3 ) << 10;
	}
	memset(p_n_quantize_y, 0, sizeof(p_n_quantize_y));
	memset(p_n_quantize_uv, 0, sizeof(p_n_quantize_uv));
	memset(p_n_cos, 0, sizeof(p_n_cos));
	mdec_cos_precalc();
}

static inline uint16_t psxreadword( uint32_t *p_n_psxram, uint32_t n_address )
{
	return *( (uint16_t *)( (uint8_t *)p_n_psxram + WORD_XOR_LE( n_address ) ) );
}

const uint32_t psxmdec::m_p_n_mdec_zigzag[ DCTSIZE2 ] =
{
		0,  1,  8, 16,  9,  2,  3, 10,
	17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34,
	27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36,
	29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46,
	53, 60, 61, 54, 47, 55, 62, 63
};

void psxmdec::mdec_cos_precalc()
{
	uint32_t n_x;
	uint32_t n_y;
	uint32_t n_u;
	uint32_t n_v;
	int32_t *p_n_precalc = p_n_cos_precalc;

	for( n_y = 0; n_y < 8; n_y++ )
	{
		for( n_x = 0; n_x < 8; n_x++ )
		{
			for( n_v = 0; n_v < 8; n_v++ )
			{
				for( n_u = 0; n_u < 8; n_u++ )
				{
					*( p_n_precalc++ ) =
						( ( p_n_cos[ ( n_u * 8 ) + n_x ] *
						p_n_cos[ ( n_v * 8 ) + n_y ] ) >> ( 30 - MDEC_COS_PRECALC_BITS ) );
				}
			}
		}
	}
}

void psxmdec::mdec_idct( int32_t *p_n_src, int32_t *p_n_dst )
{
	int32_t *p_n_precalc = p_n_cos_precalc;

	for( uint32_t n_yx = 0; n_yx < DCTSIZE2; n_yx++ )
	{
		int32_t p_n_z[ 8 ];
		int32_t *p_n_data = p_n_src;

		memset( p_n_z, 0, sizeof( p_n_z ) );

		for( uint32_t n_vu = 0; n_vu < DCTSIZE2 / 8; n_vu++ )
		{
			p_n_z[ 0 ] += p_n_data[ 0 ] * p_n_precalc[ 0 ];
			p_n_z[ 1 ] += p_n_data[ 1 ] * p_n_precalc[ 1 ];
			p_n_z[ 2 ] += p_n_data[ 2 ] * p_n_precalc[ 2 ];
			p_n_z[ 3 ] += p_n_data[ 3 ] * p_n_precalc[ 3 ];
			p_n_z[ 4 ] += p_n_data[ 4 ] * p_n_precalc[ 4 ];
			p_n_z[ 5 ] += p_n_data[ 5 ] * p_n_precalc[ 5 ];
			p_n_z[ 6 ] += p_n_data[ 6 ] * p_n_precalc[ 6 ];
			p_n_z[ 7 ] += p_n_data[ 7 ] * p_n_precalc[ 7 ];
			p_n_data += 8;
			p_n_precalc += 8;
		}

		*( p_n_dst++ ) = ( p_n_z[ 0 ] + p_n_z[ 1 ] + p_n_z[ 2 ] + p_n_z[ 3 ] +
			p_n_z[ 4 ] + p_n_z[ 5 ] + p_n_z[ 6 ] + p_n_z[ 7 ] ) >> ( MDEC_COS_PRECALC_BITS + 2 );
	}
}

static inline uint16_t mdec_unpack_run( uint16_t n_packed )
{
	return n_packed >> 10;
}

static inline int32_t mdec_unpack_val( uint16_t n_packed )
{
	return ((int32_t)((uint32_t)n_packed << 22) >> 22);
}

uint32_t psxmdec::mdec_unpack( uint32_t *p_n_psxram, uint32_t n_address )
{
	uint8_t n_z;
	int32_t n_qscale;
	uint16_t n_packed;
	int32_t *p_n_block;
	int32_t p_n_unpacked[ 64 ];
	int32_t *p_n_q;

	p_n_q = p_n_quantize_uv;
	p_n_block = m_p_n_unpacked;

	for( uint32_t n_block = 0; n_block < 6; n_block++ )
	{
		memset( p_n_unpacked, 0, sizeof( p_n_unpacked ) );

		if( n_block == 2 )
		{
			p_n_q = p_n_quantize_y;
		}
		n_packed = psxreadword( p_n_psxram, n_address );
		n_address += 2;
		if( n_packed == 0xfe00 )
		{
			break;
		}

		n_qscale = mdec_unpack_run( n_packed );
		p_n_unpacked[ 0 ] = mdec_unpack_val( n_packed ) * p_n_q[ 0 ];

		n_z = 0;
		for( ;; )
		{
			n_packed = psxreadword( p_n_psxram, n_address );
			n_address += 2;

			if( n_packed == 0xfe00 )
			{
				break;
			}
			n_z += mdec_unpack_run( n_packed ) + 1;
			if( n_z > 63 )
			{
				break;
			}
			p_n_unpacked[ m_p_n_mdec_zigzag[ n_z ] ] = ( mdec_unpack_val( n_packed ) * p_n_q[ n_z ] * n_qscale ) / 8;
		}
		mdec_idct( p_n_unpacked, p_n_block );
		p_n_block += DCTSIZE2;
	}
	return n_address;
}

static inline int32_t mdec_cr_to_r( int32_t n_cr )
{
	return ( 1435 * n_cr ) >> 10;
}

static inline int32_t mdec_cr_to_g( int32_t n_cr )
{
	return ( -731 * n_cr ) >> 10;
}

static inline int32_t mdec_cb_to_g( int32_t n_cb )
{
	return ( -351 * n_cb ) >> 10;
}

static inline int32_t mdec_cb_to_b( int32_t n_cb )
{
	return ( 1814 * n_cb ) >> 10;
}

uint16_t psxmdec::mdec_clamp_r5( int32_t n_r ) const
{
	return p_n_r5[ n_r + 128 + 256 ];
}

uint16_t psxmdec::mdec_clamp_g5( int32_t n_g ) const
{
	return p_n_g5[ n_g + 128 + 256 ];
}

uint16_t psxmdec::mdec_clamp_b5( int32_t n_b ) const
{
	return p_n_b5[ n_b + 128 + 256 ];
}

void psxmdec::mdec_makergb15( uint32_t n_address, int32_t n_r, int32_t n_g, int32_t n_b, int32_t *p_n_y, uint16_t n_stp )
{
	p_n_output[ WORD_XOR_LE( n_address + 0 ) / 2 ] = n_stp |
		mdec_clamp_r5( p_n_y[ 0 ] + n_r ) |
		mdec_clamp_g5( p_n_y[ 0 ] + n_g ) |
		mdec_clamp_b5( p_n_y[ 0 ] + n_b );

	p_n_output[ WORD_XOR_LE( n_address + 2 ) / 2 ] = n_stp |
		mdec_clamp_r5( p_n_y[ 1 ] + n_r ) |
		mdec_clamp_g5( p_n_y[ 1 ] + n_g ) |
		mdec_clamp_b5( p_n_y[ 1 ] + n_b );
}

void psxmdec::mdec_yuv2_to_rgb15( void )
{
	int32_t n_r;
	int32_t n_g;
	int32_t n_b;
	int32_t n_cb;
	int32_t n_cr;
	int32_t *p_n_cb;
	int32_t *p_n_cr;
	int32_t *p_n_y;
	uint32_t n_x;
	uint32_t n_y;
	uint32_t n_z;
	uint16_t n_stp;
	int n_address = 0;

	if( ( n_0_command & ( 1L << 25 ) ) != 0 )
	{
		n_stp = 0x8000;
	}
	else
	{
		n_stp = 0x0000;
	}

	p_n_cr = &m_p_n_unpacked[ 0 ];
	p_n_cb = &m_p_n_unpacked[ DCTSIZE2 ];
	p_n_y = &m_p_n_unpacked[ DCTSIZE2 * 2 ];

	for( n_z = 0; n_z < 2; n_z++ )
	{
		for( n_y = 0; n_y < 4; n_y++ )
		{
			for( n_x = 0; n_x < 4; n_x++ )
			{
				n_cr = *( p_n_cr );
				n_cb = *( p_n_cb );
				n_r = mdec_cr_to_r( n_cr );
				n_g = mdec_cr_to_g( n_cr ) + mdec_cb_to_g( n_cb );
				n_b = mdec_cb_to_b( n_cb );

				mdec_makergb15( ( n_address +  0 ), n_r, n_g, n_b, p_n_y, n_stp );
				mdec_makergb15( ( n_address + 32 ), n_r, n_g, n_b, p_n_y + 8, n_stp );

				n_cr = *( p_n_cr + 4 );
				n_cb = *( p_n_cb + 4 );
				n_r = mdec_cr_to_r( n_cr );
				n_g = mdec_cr_to_g( n_cr ) + mdec_cb_to_g( n_cb );
				n_b = mdec_cb_to_b( n_cb );

				mdec_makergb15( ( n_address + 16 ), n_r, n_g, n_b, p_n_y + DCTSIZE2, n_stp );
				mdec_makergb15( ( n_address + 48 ), n_r, n_g, n_b, p_n_y + DCTSIZE2 + 8, n_stp );

				p_n_cr++;
				p_n_cb++;
				p_n_y += 2;
				n_address += 4;
			}
			p_n_cr += 4;
			p_n_cb += 4;
			p_n_y += 8;
			n_address += 48;
		}
		p_n_y += DCTSIZE2;
	}
	n_decoded = ( 16 * 16 ) / 2;
}

uint16_t psxmdec::mdec_clamp8( int32_t n_r ) const
{
	return p_n_clamp8[ n_r + 128 + 256 ];
}

void psxmdec::mdec_makergb24( uint32_t n_address, int32_t n_r, int32_t n_g, int32_t n_b, int32_t *p_n_y, uint32_t n_stp )
{
	p_n_output[ WORD_XOR_LE( n_address + 0 ) / 2 ] = ( mdec_clamp8( p_n_y[ 0 ] + n_g ) << 8 ) | mdec_clamp8( p_n_y[ 0 ] + n_r );
	p_n_output[ WORD_XOR_LE( n_address + 2 ) / 2 ] = ( mdec_clamp8( p_n_y[ 1 ] + n_r ) << 8 ) | mdec_clamp8( p_n_y[ 0 ] + n_b );
	p_n_output[ WORD_XOR_LE( n_address + 4 ) / 2 ] = ( mdec_clamp8( p_n_y[ 1 ] + n_b ) << 8 ) | mdec_clamp8( p_n_y[ 1 ] + n_g );
}

void psxmdec::mdec_yuv2_to_rgb24( void )
{
	int32_t n_r;
	int32_t n_g;
	int32_t n_b;
	int32_t n_cb;
	int32_t n_cr;
	int32_t *p_n_cb;
	int32_t *p_n_cr;
	int32_t *p_n_y;
	uint32_t n_x;
	uint32_t n_y;
	uint32_t n_z;
	uint32_t n_stp;
	int n_address = 0;

	if( ( n_0_command & ( 1L << 25 ) ) != 0 )
	{
		n_stp = 0x80008000;
	}
	else
	{
		n_stp = 0x00000000;
	}

	p_n_cr = &m_p_n_unpacked[ 0 ];
	p_n_cb = &m_p_n_unpacked[ DCTSIZE2 ];
	p_n_y = &m_p_n_unpacked[ DCTSIZE2 * 2 ];

	for( n_z = 0; n_z < 2; n_z++ )
	{
		for( n_y = 0; n_y < 4; n_y++ )
		{
			for( n_x = 0; n_x < 4; n_x++ )
			{
				n_cr = *( p_n_cr );
				n_cb = *( p_n_cb );
				n_r = mdec_cr_to_r( n_cr );
				n_g = mdec_cr_to_g( n_cr ) + mdec_cb_to_g( n_cb );
				n_b = mdec_cb_to_b( n_cb );

				mdec_makergb24( ( n_address +  0 ), n_r, n_g, n_b, p_n_y, n_stp );
				mdec_makergb24( ( n_address + 48 ), n_r, n_g, n_b, p_n_y + 8, n_stp );

				n_cr = *( p_n_cr + 4 );
				n_cb = *( p_n_cb + 4 );
				n_r = mdec_cr_to_r( n_cr );
				n_g = mdec_cr_to_g( n_cr ) + mdec_cb_to_g( n_cb );
				n_b = mdec_cb_to_b( n_cb );

				mdec_makergb24( ( n_address + 24 ), n_r, n_g, n_b, p_n_y + DCTSIZE2, n_stp );
				mdec_makergb24( ( n_address + 72 ), n_r, n_g, n_b, p_n_y + DCTSIZE2 + 8, n_stp );

				p_n_cr++;
				p_n_cb++;
				p_n_y += 2;
				n_address += 6;
			}
			p_n_cr += 4;
			p_n_cb += 4;
			p_n_y += 8;
			n_address += 72;
		}
		p_n_y += DCTSIZE2;
	}
	n_decoded = ( 24 * 16 ) / 2;
}

void psxmdec::dma_write( uint32_t *p_n_psxram, uint32_t n_address, int32_t n_size )
{
	int n_index;

	mdec_debug( "mdec0_write( %08x, %08x )\n", n_address, n_size );

	switch( n_0_command >> 28 )
	{
	case 0x3:
		mdec_debug( "mdec decode %08x %08x %08x\n", n_0_command, n_address, n_size );
		n_0_address = n_address;
		n_0_size = n_size * 4;
		n_1_status |= ( 1L << 29 );
		break;
	case 0x4:
		mdec_debug( "mdec quantize table %08x %08x %08x\n", n_0_command, n_address, n_size );
		n_index = 0;
		while( n_size > 0 )
		{
			if( n_index < DCTSIZE2 )
			{
				p_n_quantize_y[ n_index + 0 ] = ( p_n_psxram[ n_address / 4 ] >> 0 ) & 0xff;
				p_n_quantize_y[ n_index + 1 ] = ( p_n_psxram[ n_address / 4 ] >> 8 ) & 0xff;
				p_n_quantize_y[ n_index + 2 ] = ( p_n_psxram[ n_address / 4 ] >> 16 ) & 0xff;
				p_n_quantize_y[ n_index + 3 ] = ( p_n_psxram[ n_address / 4 ] >> 24 ) & 0xff;
			}
			else if( n_index < DCTSIZE2 * 2 )
			{
				p_n_quantize_uv[ n_index + 0 - DCTSIZE2 ] = ( p_n_psxram[ n_address / 4 ] >> 0 ) & 0xff;
				p_n_quantize_uv[ n_index + 1 - DCTSIZE2 ] = ( p_n_psxram[ n_address / 4 ] >> 8 ) & 0xff;
				p_n_quantize_uv[ n_index + 2 - DCTSIZE2 ] = ( p_n_psxram[ n_address / 4 ] >> 16 ) & 0xff;
				p_n_quantize_uv[ n_index + 3 - DCTSIZE2 ] = ( p_n_psxram[ n_address / 4 ] >> 24 ) & 0xff;
			}
			n_index += 4;
			n_address += 4;
			n_size--;
		}
		break;
	case 0x6:
		mdec_debug( "mdec cosine table %08x %08x %08x\n", n_0_command, n_address, n_size );
		n_index = 0;
		while( n_size > 0 )
		{
			p_n_cos[ n_index + 0 ] = (int16_t)( ( p_n_psxram[ n_address / 4 ] >> 0 ) & 0xffff );
			p_n_cos[ n_index + 1 ] = (int16_t)( ( p_n_psxram[ n_address / 4 ] >> 16 ) & 0xffff );
			n_index += 2;
			n_address += 4;
			n_size--;
		}
		mdec_cos_precalc();
		break;
	default:
		mdec_debug( "mdec unknown command %08x %08x %08x\n", n_0_command, n_address, n_size );
		break;
	}
}

void psxmdec::dma_read( uint32_t *p_n_psxram, uint32_t n_address, int32_t n_size )
{
	uint32_t n_this;
	uint32_t n_nextaddress;

	mdec_debug( "mdec1_read( %08x, %08x )\n", n_address, n_size );
	if( ( n_0_command & ( 1L << 29 ) ) != 0 && n_0_size != 0 )
	{
		while( n_size > 0 )
		{
			if( n_decoded == 0 )
			{
				if( (int)n_0_size <= 0 )
				{
					mdec_debug( "ran out of data %08x\n", n_size );
					n_0_size = 0;
					break;
				}

				n_nextaddress = mdec_unpack( p_n_psxram, n_0_address );
				n_0_size -= n_nextaddress - n_0_address;
				n_0_address = n_nextaddress;

				if( ( n_0_command & ( 1L << 27 ) ) != 0 )
				{
					mdec_yuv2_to_rgb15();
				}
				else
				{
					mdec_yuv2_to_rgb24();
				}
				n_offset = 0;
				while((psxreadword( p_n_psxram, n_0_address ) == 0xfe00) && n_0_size)
				{
					n_0_address += 2;  // eat up 0xfe00
					n_0_size -= 2;
				}
			}

			n_this = n_decoded;
			if( n_this > n_size )
			{
				n_this = n_size;
			}
			n_decoded -= n_this;

			memcpy( (uint8_t *)p_n_psxram + n_address, (uint8_t *)p_n_output + n_offset, n_this * 4 );
			n_offset += n_this * 4;
			n_address += n_this * 4;
			n_size -= n_this;
		}

		if( (int)n_0_size < 0 )
		{
			mdec_debug( "ran out of data %d\n", n_0_size );
		}
	}
	else
	{
		mdec_debug( "mdec1_read no conversion :%08x:%08x:\n", n_0_command, n_0_size );
	}
	if((int)n_0_size <= 0)
		n_1_status &= ~( 1L << 29 );
}


// ---------------------------------------------------------------------------
// FBNeo glue

static psxmdec mdec;
static INT32 mdec_started = 0;

void PsxMdecReset()
{
	if (!mdec_started) { mdec.start(); mdec_started = 1; }
	mdec.reset();
}

void PsxMdecWrite(INT32 reg, UINT32 data)
{
	if (reg == 0) mdec.n_0_command = data;
	else {
		mdec.n_1_command = data;
		if (data & 0x80000000) mdec.reset();
	}
}

UINT32 PsxMdecRead(INT32 reg)
{
	if (reg == 0) return 0;
	return mdec.n_1_status;
}

// The DMA callbacks take byte addresses; MAME's MDEC indexes RAM with them
// directly, so mask into the RAM size first.
void PsxMdecDmaWrite(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask)
{
	mdec.dma_write(ram, addr & ram_mask, words);
}

void PsxMdecDmaRead(UINT32 *ram, UINT32 addr, INT32 words, UINT32 ram_mask)
{
	if (((addr & ram_mask) + words * 4) > ram_mask + 1) words = ((ram_mask + 1) - (addr & ram_mask)) / 4;
	mdec.dma_read(ram, addr & ram_mask, words);
}

void PsxMdecScan(INT32 nAction)
{
	SCAN_VAR(mdec.n_decoded);
	SCAN_VAR(mdec.n_offset);
	SCAN_VAR(mdec.p_n_output);
	SCAN_VAR(mdec.p_n_quantize_y);
	SCAN_VAR(mdec.p_n_quantize_uv);
	SCAN_VAR(mdec.p_n_cos);
	SCAN_VAR(mdec.n_0_command);
	SCAN_VAR(mdec.n_0_address);
	SCAN_VAR(mdec.n_0_size);
	SCAN_VAR(mdec.n_1_command);
	SCAN_VAR(mdec.n_1_status);
	SCAN_VAR(mdec.m_p_n_unpacked);

	if (nAction & ACB_WRITE) mdec.cos_precalc();
}
