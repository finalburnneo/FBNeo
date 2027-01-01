/**********************************************************************

CPS3 Driver (preliminary)

Decryption by Andreas Naive

Driver by David Haywood
 with help from Tomasz Slanina and ElSemi

Sound emulation by Philip Bennett

SCSI code by ElSemi

Latest fixes by MetalliC

**********************************************************************

Port to FBA by OopsWare

**********************************************************************/

#include "cps3.h"
#include "sh2_intf.h"

#define	BE_GFX		1
#define BE_GFX_CRAM 0   // do not touch!
//#define	FAST_BOOT	1

static UINT8 *Mem = NULL, *MemEnd = NULL;
static UINT8 *RamStart, *RamEnd;

static UINT8 *RomBios;
static UINT8 *RomGame;
static UINT8 *RomGame_D;
static UINT8 *RomUser;

static UINT8 *RamMain;
static UINT32 *RamSpr;
static UINT32 *SprList;
static UINT16 *RamPal;

static UINT32 *RamCRam;

static UINT32 *RamSS;

static UINT32 *RamVReg;
static UINT32 *RamVRegBuf;

static UINT8 *RamC000;
static UINT8 *RamC000_D;

static UINT16 *EEPROM;

UINT16 *Cps3CurPal;
static UINT32 *RamScreen;

UINT8 cps3_reset = 0;
UINT8 cps3_palette_change = 0;

UINT32 cps3_key1, cps3_key2, cps3_isSpecial;
UINT32 cps3_bios_test_hack, cps3_game_test_hack;
UINT32 cps3_speedup_ram_address, cps3_speedup_code_address;
UINT8 cps3_dip;
UINT8 cps3_fake_dip;
UINT32 cps3_region_address, cps3_ncd_address;

static UINT32 cps3_data_rom_size;

UINT8 Cps3But1[16];
UINT8 Cps3But2[16];
UINT8 Cps3But3[16];

static UINT16 Cps3Input[4] = {0, 0, 0, 0};

static ClearOpposite<2, UINT16> clear_opposite;

static UINT32 ss_bank_base = 0;
static UINT32 ss_pal_base = 0;

static UINT32 cram_bank = 0;
static UINT16 cps3_current_eeprom_read = 0;
static UINT32 gfxflash_bank = 0;

static UINT32 paldma_source = 0;
static UINT32 paldma_dest = 0;
static UINT32 paldma_fade = 0;
static UINT32 paldma_length = 0;

static UINT32 chardma_source = 0;
static UINT32 chardma_table_address = 0;

// dma status bits, and cycle of the current frame when each dma ends (0: not running)
#define DMA_PALETTE		0x02
#define DMA_CHARACTER	0x04
static UINT16 dma_status = 0;
static INT32 dma_end[2];

// dip "SH7604 Timing": cache, pipeline and wait states of the sh-2, duration of the dmas. when off, a cheap approximation
static INT32 sh7604_timing = 0;
static INT32 dma_timer = 0;
static INT32 cps_int10_cnt = 0;

// measured on hardware (issue #3014), in clocks of the 42.954545 MHz crystal: 82 colors per line of 2730 clocks,
// 17811.6 clocks for 4096 decompressed bytes, plus the start of a transfer
#define CPS3_CPU_CLOCK		25000000
#define PALDMA_CYCLES(n)	((INT32)(((n) * (2730.0 / 82.0) + 1365.0) * CPS3_CPU_CLOCK / 42954545.0))
#define CHARDMA_CYCLES(n)	((INT32)(((n) * (17811.6 / 4096.0) + 600.0) * CPS3_CPU_CLOCK / 42954545.0))

// the refresh of the work ram stops the cpu 6.56 cycles out of 400: taken in REFRESH_PARTS times per frame, away from
// the vblank and from the sh-2 timer interrupts of sfiii3 (4 per frame), whose order must not change
#define REFRESH_PARTS		4
#define REFRESH_RATE		(6.56 / 400.0)

static void cps3_dma_start(INT32 type, INT32 cycles)
{
	if (!sh7604_timing) {
		if (type == DMA_CHARACTER) {
			Sh2SetIRQLine(10, CPU_IRQSTATUS_ACK);
		} else {
			dma_status |= type;
			dma_timer = ((CPS3_CPU_CLOCK / 1000000) * 100);
			Sh2StopRun();
		}
		return;
	}

	dma_status |= type;
	dma_end[type == DMA_CHARACTER] = Sh2TotalCycles() + ((cycles > 0) ? cycles : 1);
	Sh2StopRun();
}

static UINT16 spritelist_dma = 0;
static UINT16 spritelist_dma_prev = 0;

static INT32 cps3_gfx_width, cps3_gfx_height;
static INT32 cps3_gfx_max_x;

static INT32 nExtraCycles;

// -- AMD/Fujitsu 29F016 --------------------------------------------------

enum {
	FM_NORMAL,	// normal read/write
	FM_READID,	// read ID
	FM_READSTATUS,	// read status
	FM_WRITEPART1,	// first half of programming, awaiting second
	FM_CLEARPART1,	// first half of clear, awaiting second
	FM_SETMASTER,	// first half of set master lock, awaiting on/off
	FM_READAMDID1,	// part 1 of alt ID sequence
	FM_READAMDID2,	// part 2 of alt ID sequence
	FM_READAMDID3,	// part 3 of alt ID sequence
	FM_ERASEAMD1,	// part 1 of AMD erase sequence
	FM_ERASEAMD2,	// part 2 of AMD erase sequence
	FM_ERASEAMD3,	// part 3 of AMD erase sequence
	FM_ERASEAMD4,	// part 4 of AMD erase sequence
	FM_BYTEPROGRAM
};

typedef struct
{
	INT32 status;
	INT32 flash_mode;
	INT32 flash_master_lock;
} cps3_flash_chip;

static cps3_flash_chip main_flash;

void cps3_flash_init(cps3_flash_chip * chip/*, void *data*/)
{
	memset(chip, 0, sizeof(cps3_flash_chip));
	chip->status = 0x80;
	chip->flash_mode = FM_NORMAL;
	chip->flash_master_lock = 0;
}

UINT32 cps3_flash_read(cps3_flash_chip * chip, UINT32 addr)
{
	switch( chip->flash_mode ) {
	case FM_READAMDID3:
	case FM_READID:
		
		switch (addr & 0x7fffff) {
			case 0:	return 0x04040404;	//(c->maker_id << 0) | (c->maker_id << 8) | (c->maker_id << 16) | (c->maker_id << 24);
			case 4: return 0xadadadad;	//(c->device_id << 0) | (c->device_id << 8) | (c->device_id << 16) | (c->device_id << 24);
			case 8: return 0x00000000;
			//case 12: return (c->flash_master_lock) ? 0x01010101 : 0x00000000
		}
		return 0;

	case FM_ERASEAMD4:
		chip->status ^= ( 1 << 6 ) | ( 1 << 2 );
	case FM_READSTATUS:
		return (chip->status << 0) | (chip->status << 8) | (chip->status << 16) | (chip->status << 24);

	case FM_NORMAL:
	default:
		//
		return 0;
	}
}

void cps3_flash_write(cps3_flash_chip * chip, UINT32 addr, UINT32 data)
{
	bprintf(1, _T("FLASH to write long value %8x to location %8x\n"), data, addr);
	
	switch( chip->flash_mode )	{
	case FM_NORMAL:
	case FM_READSTATUS:
	case FM_READID:
	case FM_READAMDID3:
		switch( data & 0xff ) {
		case 0xf0:
		case 0xff: chip->flash_mode = FM_NORMAL;	break;
		case 0x90: chip->flash_mode = FM_READID;	break;
		case 0x40:
		case 0x10: chip->flash_mode = FM_WRITEPART1;break;
		case 0x50:	// clear status reg
			chip->status = 0x80;
			chip->flash_mode = FM_READSTATUS;
			break;
		case 0x20: chip->flash_mode = FM_CLEARPART1;break;
		case 0x60: chip->flash_mode = FM_SETMASTER;	break;
		case 0x70: chip->flash_mode = FM_READSTATUS;break;
		case 0xaa:	// AMD ID select part 1
			if ((addr & 0xffff) == (0x555 << 2))
				chip->flash_mode = FM_READAMDID1;
			break;
		default:
			//logerror( "Unknown flash mode byte %x\n", data & 0xff );
			//bprintf(1, _T("FLASH to write long value %8x to location %8x\n"), data, addr);
			break;
		}	
		break;
	case FM_READAMDID1:
		if ((addr & 0xffff) == (0x2aa <<2) && (data & 0xff) == 0x55 ) {
			chip->flash_mode = FM_READAMDID2;
		} else {
			//logerror( "unexpected %08x=%02x in FM_READAMDID1\n", address, data & 0xff );
			chip->flash_mode = FM_NORMAL;
		}
		break;
	case FM_READAMDID2:
		if ((addr & 0xffff) == (0x555<<2) && (data & 0xff) == 0x90) {
			chip->flash_mode = FM_READAMDID3;
		} else if((addr & 0xffff) == (0x555<<2) && (data & 0xff) == 0x80) {
			chip->flash_mode = FM_ERASEAMD1;
		} else if((addr & 0xffff) == (0x555<<2) && (data & 0xff) == 0xa0) {
			chip->flash_mode = FM_BYTEPROGRAM;
		} else if((addr & 0xffff) == (0x555<<2) && (data & 0xff) == 0xf0) {
			chip->flash_mode = FM_NORMAL;
		} else {
			// logerror( "unexpected %08x=%02x in FM_READAMDID2\n", address, data & 0xff );
			chip->flash_mode = FM_NORMAL;
		}
		break;				
	}
}

// ------------------------------------------------------------------------

static UINT16 rotate_left(UINT16 value, INT32 n)
{
   INT32 aux = value>>(16-n);
   return ((value<<n)|aux) & 0xffff;
}

static UINT16 rotxor(UINT16 val, UINT16 x)
{
	UINT16 res;
	res = val + rotate_left(val,2);
	res = rotate_left(res,4) ^ (res & (val ^ x));
	return res;
}

static UINT32 cps3_mask(UINT32 address, UINT32 key1, UINT32 key2)
{
	UINT16 val;
	address ^= key1;
	val = (address & 0xffff) ^ 0xffff;
	val = rotxor(val, key2 & 0xffff);
	val ^= (address >> 16) ^ 0xffff;
	val = rotxor(val, key2 >> 16);
	val ^= (address & 0xffff) ^ (key2 & 0xffff);
	return val | (val << 16);
}

static void cps3_decrypt_bios(void)
{
	UINT32 * coderegion = (UINT32 *)RomBios;
	for (INT32 i=0; i<0x20000; i+=4) {
		UINT32 xormask = cps3_mask(i, cps3_key1, cps3_key2);
		/* a bit of a hack, don't decrypt the FLASH commands which are transfered by SH2 DMA */
		if ( (i<0x1ff00) || (i>0x1ff6b) )
			coderegion[i/4] ^= xormask;
	}
}

static void cps3_decrypt_game(void)
{
	UINT32 * coderegion = (UINT32 *)RomGame;
	UINT32 * decrypt_coderegion = (UINT32 *)RomGame_D;
	
	for (INT32 i=0; i<0x1000000; i+=4) {
		UINT32 xormask = cps3_mask(i + 0x06000000, cps3_key1, cps3_key2);
		decrypt_coderegion[i/4] = coderegion[i/4] ^ xormask;
	}
}


static INT32 last_normal_byte = 0;

static UINT32 process_byte( UINT8 real_byte, UINT32 destination, INT32 max_length )
{
	UINT8 * dest = (UINT8 *) RamCRam;
	//printf("process byte for destination %08x\n", destination);
	destination &= 0x7fffff;

	if (real_byte&0x40) {
		INT32 tranfercount = 0;
		//printf("Set RLE Mode\n");
		INT32 cps3_rle_length = (real_byte&0x3f)+1;
		//printf("RLE Operation (length %08x\n", cps3_rle_length );
		while (cps3_rle_length) {
#if BE_GFX_CRAM
			dest[((destination+tranfercount)&0x7fffff)] = (last_normal_byte&0x3f);
#else
			dest[((destination+tranfercount)&0x7fffff)^3] = (last_normal_byte&0x3f);
#endif
			//cps3_char_ram_dirty[((destination+tranfercount)&0x7fffff)/0x100] = 1;
			//cps3_char_ram_is_dirty = 1;
			//printf("RLE WRite Byte %08x, %02x\n", destination+tranfercount, real_byte);

			tranfercount++;
			cps3_rle_length--;
			max_length--;
			if ((destination+tranfercount) > 0x7fffff)  return max_length;
	//      if (max_length==0) return max_length; // this is meant to abort the transfer if we exceed dest length,, not working
		}
		return tranfercount;
	} else {
		//printf("Write Normal Data\n");
#if BE_GFX_CRAM
		dest[(destination&0x7fffff)] = real_byte;
#else
		dest[(destination&0x7fffff)^3] = real_byte;
#endif
		last_normal_byte = real_byte;
		//cps3_char_ram_dirty[(destination&0x7fffff)/0x100] = 1;
		//cps3_char_ram_is_dirty = 1;
		return 1;
	}
}

static void cps3_do_char_dma( UINT32 real_source, UINT32 real_destination, UINT32 real_length )
{
	UINT8 * sourcedata = RomUser;
	INT32 length_remaining = real_length;
	last_normal_byte = 0;
	while (length_remaining) {
		UINT8 current_byte = sourcedata[ real_source ];
		real_source++;

		if (current_byte & 0x80) {
			UINT8 real_byte;
			UINT32 length_processed;
			current_byte &= 0x7f;

			real_byte = sourcedata[ (chardma_table_address+current_byte*2+0) ];
			//if (real_byte&0x80) return;
			length_processed = process_byte( real_byte, real_destination, length_remaining );
			length_remaining -= length_processed; // subtract the number of bytes the operation has taken
			real_destination += length_processed; // add it onto the destination
			if (real_destination>0x7fffff) return;
			if (length_remaining<=0) return; // if we've expired, exit

			real_byte = sourcedata[ (chardma_table_address+current_byte*2+1) ];
			//if (real_byte&0x80) return;
			length_processed = process_byte( real_byte, real_destination, length_remaining );
			length_remaining -= length_processed; // subtract the number of bytes the operation has taken
			real_destination += length_processed; // add it onto the destination
			if (real_destination>0x7fffff) return;
			if (length_remaining<=0) return;  // if we've expired, exit
		} else {
			UINT32 length_processed;
			length_processed = process_byte( current_byte, real_destination, length_remaining );
			length_remaining -= length_processed; // subtract the number of bytes the operation has taken
			real_destination += length_processed; // add it onto the destination
			if (real_destination>0x7fffff) return;
			if (length_remaining<=0) return;  // if we've expired, exit
		}
	}
}

static UINT16 lastb;
static UINT16 lastb2;

static UINT32 ProcessByte8(UINT8 b, UINT32 dst_offset)
{
	UINT8 * destRAM = (UINT8 *) RamCRam;
 	INT32 l=0;

 	if(lastb==lastb2) {	//rle
 		INT32 rle=(b+1)&0xff;

 		for(INT32 i=0;i<rle;++i) {
#if BE_GFX_CRAM
			destRAM[(dst_offset&0x7fffff)] = lastb;
#else
			destRAM[(dst_offset&0x7fffff)^3] = lastb;
#endif
			//cps3_char_ram_dirty[(dst_offset&0x7fffff)/0x100] = 1;
			//cps3_char_ram_is_dirty = 1;

			dst_offset++;
 			++l;
 		}
 		lastb2=0xffff;
 		return l;
 	} else {
 		lastb2=lastb;
 		lastb=b;
#if BE_GFX_CRAM
		destRAM[(dst_offset&0x7fffff)] = b;
#else
		destRAM[(dst_offset&0x7fffff)^3] = b;
#endif
		//cps3_char_ram_dirty[(dst_offset&0x7fffff)/0x100] = 1;
		//cps3_char_ram_is_dirty = 1;
 		return 1;
 	}
}

static void cps3_do_alt_char_dma(UINT32 src, UINT32 real_dest, UINT32 real_length )
{
	UINT8 * px = RomUser;
	UINT32 start = real_dest;
	UINT32 ds = real_dest;

	lastb=0xfffe;
	lastb2=0xffff;

	while(1) {
		UINT8 ctrl=px[ src ];
 		++src;

		for(INT32 i=0;i<8;++i) {
			UINT8 p = px[ src ];

			if(ctrl&0x80) {
				UINT8 real_byte;
				p &= 0x7f;
				real_byte = px[ (chardma_table_address+p*2+0) ];
				ds += ProcessByte8(real_byte,ds);
				real_byte = px[ (chardma_table_address+p*2+1) ];
				ds += ProcessByte8(real_byte,ds);
 			} else {
 				ds += ProcessByte8(p,ds);
 			}
 			++src;
 			ctrl<<=1;

			if((ds-start)>=real_length)
				return;
 		}
	}
}

static void cps3_process_character_dma(UINT32 address)
{
	UINT32 total = 0;

	for (INT32 i=0; i<0x1000; i+=3) {
		UINT32 dat1 = RamCRam[i+0+(address)];
		UINT32 dat2 = RamCRam[i+1+(address)];
		UINT32 dat3 = RamCRam[i+2+(address)];
		UINT32 real_source      = (dat3<<1)-0x400000;
		UINT32 real_destination =  dat2<<3;
		UINT32 real_length      = (((dat1&0x001fffff)+1)<<3);
		
		if (dat1==0x01000000) break;	// end of list marker
		
		switch ( dat1 & 0x00e00000 ) {
		case 0x00800000:
			chardma_table_address = real_source;
			total += 256;
			break;
		case 0x00400000:
			cps3_do_char_dma( real_source, real_destination, real_length );
			total += real_length;
			break;
		case 0x00600000:
			//bprintf(PRINT_NORMAL, _T("Character DMA (alt) start %08x to %08x with %d\n"), real_source, real_destination, real_length);
			/* 8bpp DMA decompression
			   - this is used on SFIII NG Sean's Stage ONLY */
			cps3_do_alt_char_dma( real_source, real_destination, real_length );
			total += real_length;
			break;
		case 0x00000000:
			// Red Earth need this. 8192 byte trans to 0x00003000 (from 0x007ec000???)
			// seems some stars(6bit alpha) without compress
			//bprintf(PRINT_NORMAL, _T("Character DMA (redearth) start %08x to %08x with %d\n"), real_source, real_destination, real_length);

			//memcpy( (UINT8 *)RamCRam + real_destination, RomUser + real_source, real_length );
			for (INT32 j = 0; j < real_length; j++)
				((UINT8 *)RamCRam)[real_destination + j] = RomUser[(real_source + j) ^ 3];
			total += real_length;
			break;
		default:
			bprintf(PRINT_NORMAL, _T("Character DMA Unknown DMA List Command Type %08x\n"), dat1);
		}
	}

	if (total) cps3_dma_start(DMA_CHARACTER, CHARDMA_CYCLES(total));
}

static INT32 MemIndex()
{
	UINT8 *Next; Next = Mem;
	RomBios 	= Next; Next += 0x0080000;

	RomUser		= Next; Next += cps3_data_rom_size;	// 0x5000000;
	
	RomGame 	= Next; Next += 0x1000000;
	RomGame_D 	= Next; Next += 0x1000000;

	RamStart	= Next;
	
	RamC000		= Next; Next += 0x0000400;
	RamC000_D	= Next; Next += 0x0000400;

	RamMain		= Next; Next += 0x0080000;

	RamPal		= (UINT16 *) Next; Next += 0x0020000 * sizeof(UINT16);
	RamSpr		= (UINT32 *) Next; Next += (0x0080000/4) * sizeof(UINT32);
	SprList		= (UINT32 *) Next; Next += (0x0080000/4) * sizeof(UINT32);

	RamCRam		= (UINT32 *) Next; Next += 0x0200000 * sizeof(UINT32);
	RamSS		= (UINT32 *) Next; Next += 0x0004000 * sizeof(UINT32);
	
	RamVReg		= (UINT32 *) Next; Next += 0x0000040 * sizeof(UINT32);
	RamVRegBuf  = (UINT32 *) Next; Next += 0x0000040 * sizeof(UINT32);

	RamEnd		= Next;
	
	EEPROM		= (UINT16 *) Next; Next += 0x0000100 * sizeof(UINT16);
	
	Cps3CurPal  = (UINT16 *) Next; Next += 0x020002 * sizeof(UINT16); // iq_132 - layer disable, +1 to keep things aligned
	RamScreen	= (UINT32 *) Next; Next += (512 * 2) * (224 * 2 + 32) * sizeof(UINT32);

	MemEnd		= Next;
	return 0;
}

UINT8 __fastcall cps3ReadByte(UINT32 addr)
{
	addr &= 0xc7ffffff;
	
//	switch (addr) {
//
//	default:
//		bprintf(PRINT_NORMAL, _T("Attempt to read byte value of location %8x\n"), addr);
//	}
	return 0;
}

UINT16 __fastcall cps3ReadWord(UINT32 addr)
{
	addr &= 0xc7ffffff;
	
	switch (addr) {
	
	// redearth will read this !!!
#if 0
	case 0x040c0000:
		return RamVReg[0] >> 16;
	case 0x040c0002:
		return RamVReg[0] & 0xffff;
	case 0x040c0004:
		return RamVReg[1] >> 16;
	case 0x040c0006:
		return RamVReg[1] & 0xffff;
#else
	case 0x040c0000:
	case 0x040c0002:
	case 0x040c0004:
	case 0x040c0006:
		return 0;
#endif

	case 0x040c000c:
		return dma_status;

	case 0x040c000e: // ??
		return 0;

	case 0x05000000: return ~Cps3Input[1];
	case 0x05000002: return ~Cps3Input[0];
	case 0x05000004: return ~Cps3Input[3];
	case 0x05000006: return ~Cps3Input[2];

	case 0x05140000:
	case 0x05140002:
		// cd-rom read
		
		break;
		
	default:
		if ((addr >= 0x05000a00) && (addr < 0x05000a20)) {
			// cps3_unk_io_r
			return 0xffff;
		} else
		if ((addr >= 0x05001000) && (addr < 0x05001204)) {
			// EEPROM
			addr -= 0x05001000;
			if (addr >= 0x100 && addr < 0x180) {
#ifdef LSB_FIRST
			cps3_current_eeprom_read = EEPROM[((addr-0x100) >> 1) ^ 1];
#else
			cps3_current_eeprom_read = EEPROM[((addr-0x100) >> 1)];
#endif
			} else
			if (addr == 0x202)
				return cps3_current_eeprom_read;
		} else
		bprintf(PRINT_NORMAL, _T("Attempt to read word value of location %8x\n"), addr);
	}
	return 0;
}

UINT32 __fastcall cps3ReadLong(UINT32 addr)
{
	addr &= 0xc7ffffff;
		
	switch (addr) {
	case 0x04200000:
		bprintf(PRINT_NORMAL, _T("GFX Read Flash ID, cram bank %04x gfx flash bank: %04x\n"), cram_bank, gfxflash_bank);
		return 0x0404adad;

	default:
		bprintf(PRINT_NORMAL, _T("Attempt to read long value of location %8x\n"), addr);
	}
	return 0;
}

void __fastcall cps3WriteByte(UINT32 addr, UINT8 data)
{
	addr &= 0xc7ffffff;
	
	switch (addr) {
	
	// cps3_ss_bank_base_w
	case 0x05050020: ss_bank_base = ( ss_bank_base  & 0x00ffffff ) | (data << 24); break;
	case 0x05050021: ss_bank_base = ( ss_bank_base  & 0xff00ffff ) | (data << 16); break;
	case 0x05050022: ss_bank_base = ( ss_bank_base  & 0xffff00ff ) | (data <<  8); break;
	case 0x05050023: ss_bank_base = ( ss_bank_base  & 0xffffff00 ) | (data <<  0); break;

	// cps3_ss_pal_base_w
	case 0x05050024: ss_pal_base = ( ss_pal_base & 0x00ff ) | (data << 8); break;
	case 0x05050025: ss_pal_base = ( ss_pal_base & 0xff00 ) | (data << 0); break;
	case 0x05050026: break;
	case 0x05050027: break;

	default:
		if ((addr >= 0x05050000) && (addr < 0x05060000)) {
			// VideoReg

		} else
			bprintf(PRINT_NORMAL, _T("Attempt to write byte value   %02x to location %8x\n"), data, addr);
	}
}

inline static UINT8 cps3_get_fade(INT32 c, INT32 f)
{
	// bit 7 unused, explicit masked out
	// bit 6 fade enable / disable
	// bit 5 fade mode (1 = invert input values and output)
	// bit 4-0 fade value
	if ((f & 0x7f) == 0x7f) return 30; // full white doesn't reach 31
	if (f & 0x40) // Fading enable / disable
		c = (f & 0x20) ? ((((c ^ 0x1f) * (~f & 0x1f)) >> 5) ^ 0x1f) : (c * (f & 0x1f) >> 5);
	return c;
}

static inline UINT32 cps3_get_color(UINT16 data)
{
	INT32 r = (data & 0x001F) << 3;	// Red
	INT32 g = (data & 0x03E0) >> 2;	// Green
	INT32 b = (data & 0x7C00) >> 7;	// Blue

	r |= r >> 5;
	g |= g >> 5;
	b |= b >> 5;

	return BurnHighCol(r, g, b, 0);
}

static void bankswitch_cram()
{
	Sh2MapMemory(((UINT8 *)RamCRam) + (cram_bank << 20), 0x04100000, 0x041fffff, MAP_RAM);
}

void __fastcall cps3WriteWord(UINT32 addr, UINT16 data)
{
	addr &= 0xc7ffffff;
	
	switch (addr) {

	case 0x040c0080: break;
	case 0x040c0082:
		spritelist_dma_prev = spritelist_dma;
		spritelist_dma = data;
		if ((spritelist_dma & 9) == 8 && (spritelist_dma_prev & 9) == 9) // 0->1
		{
			for (int i = 0; i < 0x2000/4; i += 4)
			{
				memcpy(SprList + i, RamSpr + i, 4*sizeof(UINT32)); // copy main list record
				UINT32 dat = RamSpr[i];
				if (dat & 0x80000000)
					break;
				UINT32 offs =   (dat & 0x00007fff) << 2;
				UINT32 length = (dat & 0x01ff0000) >> 16;
				memcpy(SprList + offs, RamSpr + offs, length*4*sizeof(UINT32)); // copy sublist
			}
			memcpy(RamVRegBuf, RamVReg, 0x40 * sizeof(UINT32));
		}
		break;

	case 0x040c0084: break;
	case 0x040c0086:
		if (cram_bank != (data & 7)) {
			cram_bank = data & 7;
			//bprintf(PRINT_NORMAL, _T("CRAM bank set to %d\n"), data);
			bankswitch_cram();
		}
		break;

	case 0x040c0088:
	//case 0x040c008a:
		gfxflash_bank = data - 2;
		//bprintf(PRINT_NORMAL, _T("gfxflash bank set to %04x\n"), data);
		break;
	
	// cps3_characterdma_w
	//case 0x040c0094:
	case 0x040c0096: 
		chardma_source = data; 
		break;
	case 0x040c0098:
	//case 0x040c009a:
		if (data & 0x0040)
			cps3_process_character_dma( chardma_source | ((data & 0x003f) << 16) );
		break;

	// cps3_palettedma_w
	case 0x040c00a0: paldma_source = (paldma_source & 0x0000ffff) | (data << 16); break;
	case 0x040c00a2: paldma_source = (paldma_source & 0xffff0000) | (data <<  0); break;
	case 0x040c00a4: paldma_dest = (paldma_dest & 0x0000ffff) | (data << 16); break;
	case 0x040c00a6: paldma_dest = (paldma_dest & 0xffff0000) | (data <<  0); break;
	case 0x040c00a8: paldma_fade = (paldma_fade & 0x0000ffff) | (data << 16); break;
	case 0x040c00aa: paldma_fade = (paldma_fade & 0xffff0000) | (data <<  0); break;
	case 0x040c00ac: paldma_length = data; break;
	case 0x040c00ae:
		//bprintf(PRINT_NORMAL, _T("palettedma [%04x]  from %08x to %08x fade %08x size %d\n"), data, (paldma_source << 1), paldma_dest, paldma_fade, paldma_length);
		if (data & 0x0002) {
			for (UINT32 i=0; i<paldma_length; i++) {
				UINT16 * src = (UINT16 *)RomUser;
				UINT16 coldata = src[(paldma_source - 0x200000 + i)];
				
#ifdef LSB_FIRST
				coldata = (coldata << 8) | (coldata >> 8);
#endif

				UINT32 r = (coldata & 0x001F) >>  0;
				UINT32 g = (coldata & 0x03E0) >>  5;
				UINT32 b = (coldata & 0x7C00) >> 10;
				if (paldma_fade & 0x40400040) {
					r = cps3_get_fade(r, (paldma_fade & 0x007f0000)>>16);
					g = cps3_get_fade(g, (paldma_fade & 0x7f000000)>>24);
					b = cps3_get_fade(b, (paldma_fade & 0x0000007f)>>0);
					coldata = (coldata & 0x8000) | (r << 0) | (g << 5) | (b << 10);
				}
				
#ifdef LSB_FIRST
				RamPal[(paldma_dest + i) ^ 1] = coldata;
#else
				RamPal[(paldma_dest + i)] = coldata;
#endif
				Cps3CurPal[(paldma_dest + i) ] = cps3_get_color(coldata);
			}

			cps3_dma_start(DMA_PALETTE, PALDMA_CYCLES(paldma_length));
		}
		break;
	
	case 0x04200554:
	case 0x04200aaa:
		// gfx flash command 
		// "0xaa 0x55 0x90" set flash to get id 
		// "0xaa 0x55 0xf0" set flash to normal read
		break;
	
	// cps3_ss_bank_base_w
	case 0x05050020: ss_bank_base = ( ss_bank_base  & 0x0000ffff ) | (data << 16); break;
	case 0x05050022: ss_bank_base = ( ss_bank_base  & 0xffff0000 ) | (data <<  0); break;

	// cps3_ss_pal_base_w
	case 0x05050024: ss_pal_base = data; break;
	case 0x05050026: break;
			
	case 0x05100000:
		Sh2SetIRQLine(12, CPU_IRQSTATUS_NONE);
		break;
	case 0x05110000:
		Sh2SetIRQLine(10, CPU_IRQSTATUS_NONE);
		break;

	case 0x05140000:
	case 0x05140002:
		// cd-rom read
		
		break;
			
	default:
		if ((addr >= 0x040c0000) && (addr < 0x040c0100)) {
			// 0x040C0000 ~ 0x040C001f : cps3_unk_vidregs
			// 0x040C0020 ~ 0x040C002b : tilemap20_regs_base
			// 0x040C0030 ~ 0x040C003b : tilemap30_regs_base
			// 0x040C0040 ~ 0x040C004b : tilemap40_regs_base
			// 0x040C0050 ~ 0x040C005b : tilemap50_regs_base
			// 0x040C0060 ~ 0x040C007f : cps3_fullscreenzoom

			addr &= 0xff;
#ifdef LSB_FIRST
			((UINT16 *)RamVReg)[ (addr >> 1) ^ 1 ] = data;
#else
			((UINT16 *)RamVReg)[ (addr >> 1) ] = data;
#endif
			
		} else
		if ((addr >= 0x05000000) && (addr < 0x05001000)) {
			
			
		} else 
		if ((addr >= 0x05001000) && (addr < 0x05001204)) {
			// EEPROM
			addr -= 0x05001000;
			if ((addr>=0x080) && (addr<0x100))
#ifdef LSB_FIRST
			EEPROM[((addr-0x080) >> 1) ^ 1] = data;
#else
			EEPROM[((addr-0x080) >> 1)] = data;
#endif
		} else
		if ((addr >= 0x05050000) && (addr < 0x05060000)) {
			// unknow i/o

		} else
				
		bprintf(PRINT_NORMAL, _T("Attempt to write word value %04x to location %8x\n"), data, addr);
	}
}

void __fastcall cps3WriteLong(UINT32 addr, UINT32 data)
{
	addr &= 0xc7ffffff;
	
	switch (addr) {
	case 0x07ff000c:
	case 0x07ff0048:
		// some unknown data write by DMA 0 while bootup
		break;

	default:
		bprintf(PRINT_NORMAL, _T("Attempt to write long value %8x to location %8x\n"), data, addr);
	}
}

void __fastcall cps3C0WriteByte(UINT32 addr, UINT8 data)
{
	bprintf(PRINT_NORMAL, _T("C0 Attempt to write byte value %2x to location %8x\n"), data, addr);
}

void __fastcall cps3C0WriteWord(UINT32 addr, UINT16 data)
{
	bprintf(PRINT_NORMAL, _T("C0 Attempt to write word value %4x to location %8x\n"), data, addr);
}

void __fastcall cps3C0WriteLong(UINT32 addr, UINT32 data)
{
	if (addr < 0xc0000400) {
		*(UINT32 *)(RamC000 + (addr & 0x3ff)) = data;
		*(UINT32 *)(RamC000_D + (addr & 0x3ff)) = data ^ cps3_mask(addr, cps3_key1, cps3_key2);
		return ;
	}
	bprintf(PRINT_NORMAL, _T("C0 Attempt to write long value %8x to location %8x\n"), data, addr);
}

// If fastboot != 1 

UINT8 __fastcall cps3RomReadByte(UINT32 addr)
{
//	bprintf(PRINT_NORMAL, _T("Rom Attempt to read byte value of location %8x\n"), addr);
	addr &= 0xc7ffffff;
#ifdef LSB_FIRST
	addr ^= 0x03;
#endif
	return *(RomGame_D + (addr & 0x00ffffff));
}

UINT16 __fastcall cps3RomReadWord(UINT32 addr)
{
//	bprintf(PRINT_NORMAL, _T("Rom Attempt to read word value of location %8x\n"), addr);
	addr &= 0xc7ffffff;
#ifdef LSB_FIRST
	addr ^= 0x02;
#endif
	return *(UINT16 *)(RomGame_D + (addr & 0x00ffffff));
}

UINT32 __fastcall cps3RomReadLong(UINT32 addr)
{
//	bprintf(PRINT_NORMAL, _T("Rom Attempt to read long value of location %8x\n"), addr);
	addr &= 0xc7ffffff;
	
	UINT32 retvalue = cps3_flash_read(&main_flash, addr);
	if ( main_flash.flash_mode == FM_NORMAL )
		retvalue = *(UINT32 *)(RomGame_D + (addr & 0x00ffffff));
	
	UINT32 pc = Sh2GetPC(0);
	if (pc == cps3_bios_test_hack || pc == cps3_game_test_hack){
		if ( main_flash.flash_mode == FM_NORMAL )
			retvalue = *(UINT32 *)(RomGame + (addr & 0x00ffffff));
		bprintf(2, _T("CPS3 Hack : read long from %08x [%08x]\n"), addr, retvalue );
	}
	return retvalue;
}

void __fastcall cps3RomWriteByte(UINT32 addr, UINT8 data)
{
	bprintf(PRINT_NORMAL, _T("Rom Attempt to write byte value %2x to location %8x\n"), data, addr);
}

void __fastcall cps3RomWriteWord(UINT32 addr, UINT16 data)
{
	bprintf(PRINT_NORMAL, _T("Rom Attempt to write word value %4x to location %8x\n"), data, addr);
}

void __fastcall cps3RomWriteLong(UINT32 addr, UINT32 data)
{
//	bprintf(1, _T("Rom Attempt to write long value %8x to location %8x\n"), data, addr);
	addr &= 0x00ffffff;
	cps3_flash_write(&main_flash, addr, data);
	
	if ( main_flash.flash_mode == FM_NORMAL ) {
		bprintf(1, _T("Rom Attempt to write long value %8x to location %8x\n"), data, addr);
		*(UINT32 *)(RomGame + addr) = data;
		*(UINT32 *)(RomGame_D + addr) = data ^ cps3_mask(addr + 0x06000000, cps3_key1, cps3_key2);
	}
}

UINT8 __fastcall cps3RomReadByteSpe(UINT32 addr)
{
//	bprintf(PRINT_NORMAL, _T("Rom Attempt to read byte value of location %8x\n"), addr);
	addr &= 0xc7ffffff;
#ifdef LSB_FIRST
	addr ^= 0x03;
#endif
	return *(RomGame + (addr & 0x00ffffff));
}

UINT16 __fastcall cps3RomReadWordSpe(UINT32 addr)
{
//	bprintf(PRINT_NORMAL, _T("Rom Attempt to read word value of location %8x\n"), addr);
	addr &= 0xc7ffffff;
#ifdef LSB_FIRST
	addr ^= 0x02;
#endif
	return *(UINT16 *)(RomGame + (addr & 0x00ffffff));
}

UINT32 __fastcall cps3RomReadLongSpe(UINT32 addr)
{
//	bprintf(PRINT_NORMAL, _T("Rom Attempt to read long value of location %8x\n"), addr);
	addr &= 0xc7ffffff;
	
	UINT32 retvalue = cps3_flash_read(&main_flash, addr);
	if ( main_flash.flash_mode == FM_NORMAL )
		retvalue = *(UINT32 *)(RomGame + (addr & 0x00ffffff));

	return retvalue;
}

//------------------

UINT8 __fastcall cps3VidReadByte(UINT32 addr)
{
	bprintf(PRINT_NORMAL, _T("Video Attempt to read byte value of location %8x\n"), addr);
//	addr &= 0xc7ffffff;
	return 0;
}

UINT16 __fastcall cps3VidReadWord(UINT32 addr)
{
	bprintf(PRINT_NORMAL, _T("Video Attempt to read word value of location %8x\n"), addr);
//	addr &= 0xc7ffffff;
	return 0;
}

UINT32 __fastcall cps3VidReadLong(UINT32 addr)
{
	bprintf(PRINT_NORMAL, _T("Video Attempt to read long value of location %8x\n"), addr);
//	addr &= 0xc7ffffff;
	return 0;
}

void __fastcall cps3VidWriteByte(UINT32 addr, UINT8 data)
{
	bprintf(PRINT_NORMAL, _T("Video Attempt to write byte value %2x to location %8x\n"), data, addr);
}

void __fastcall cps3VidWriteWord(UINT32 addr, UINT16 data)
{
	addr &= 0xc7ffffff;
	if ((addr >= 0x04080000) && (addr < 0x040c0000)) {
		// Palette
		UINT32 palindex = (addr - 0x04080000) >> 1;
#ifdef LSB_FIRST
		RamPal[palindex ^ 1] = data;
#else
		RamPal[palindex] = data;
#endif

		Cps3CurPal[palindex] = cps3_get_color(data);
	
	} else
	bprintf(PRINT_NORMAL, _T("Video Attempt to write word value %4x to location %8x\n"), data, addr);
}

void __fastcall cps3VidWriteLong(UINT32 addr, UINT32 data)
{
	addr &= 0xc7ffffff;
	if ((addr >= 0x04080000) && (addr < 0x040c0000)) {

		if ( data != 0 )
			bprintf(PRINT_NORMAL, _T("Video Attempt to write long value %8x to location %8x\n"), data, addr);
		
		
	} else 
	bprintf(PRINT_NORMAL, _T("Video Attempt to write long value %8x to location %8x\n"), data, addr);
}


// without the sh7604 timing, the cpu sleeps until the next interrupt when it reaches the idle loop
UINT8 __fastcall cps3RamReadByte(UINT32 addr)
{
	if (addr == cps3_speedup_ram_address )
		if (Sh2GetPC(0) == cps3_speedup_code_address)
			Sh2BurnUntilInt(0);

	addr &= 0x7ffff;
#ifdef LSB_FIRST
	return *(RamMain + (addr ^ 0x03));
#else
	return *(RamMain + addr);
#endif
}

UINT16 __fastcall cps3RamReadWord(UINT32 addr)
{
	addr &= 0x7ffff;
#ifdef LSB_FIRST
	return *(UINT16 *)(RamMain + (addr ^ 0x02));
#else
	return *(UINT16 *)(RamMain + addr);
#endif
}

UINT32 __fastcall cps3RamReadLong(UINT32 addr)
{
	if (addr == cps3_speedup_ram_address )
		if (Sh2GetPC(0) == cps3_speedup_code_address)
			Sh2BurnUntilInt(0);

	addr &= 0x7ffff;
	return *(UINT32 *)(RamMain + addr);
}

static void cps3_set_timings(INT32 enable)
{
	UINT32 start = cps3_speedup_ram_address & 0x030000;

	if (!enable && (dma_end[0] || dma_end[1])) {	// end of the dmas in progress
		dma_end[0] = dma_end[1] = 0;
		dma_timer = 1;
	}

	sh7604_timing = enable;
	Sh2SetTimings(0, enable);

	if (enable) {
		Sh2MapMemory(RamMain + start, 0x02000000 | start, 0x0200ffff | start, MAP_READ);
	} else {
		Sh2MapHandler(5, 0x02000000 | start, 0x0200ffff | start, MAP_READ);
	}
}

// CPS3 Region Patch
static void Cps3PatchRegion()
{
	if ( cps3_region_address ) {

		bprintf(0, _T("Region: %02x -> %02x\n"), RomBios[cps3_region_address], (RomBios[cps3_region_address] & 0xf0) | (cps3_dip & 0x0f));				

		RomBios[cps3_region_address] = (RomBios[cps3_region_address] & 0xf0) | (cps3_dip & 0x7f);

		if ( cps3_ncd_address ) {
			if (cps3_dip & 0x10)
				RomBios[cps3_ncd_address] |= 0x01;
			else
				RomBios[cps3_ncd_address] &= 0xfe;
		}
	}
}

static INT32 Cps3Reset()
{
	memset(RamStart, 0, RamEnd - RamStart);

	// re-map cram_bank
	cram_bank = 0;
	bankswitch_cram();

	Cps3PatchRegion();
	
	// [CD-ROM not emulated] All CHD drivers cause a Guru Meditation with the normal bios boot.
	if ((!BurnDrvGetHardwareCode()) & HARDWARE_CAPCOM_CPS3_NO_CD){
		// normal boot
		Sh2Reset();
	} else {
		// fast boot
		if (cps3_isSpecial) {
			Sh2Reset( *(UINT32 *)(RomGame + 0), *(UINT32 *)(RomGame + 4) );
			Sh2SetVBR(0x06000000);
		} else {
			Sh2Reset( *(UINT32 *)(RomGame_D + 0), *(UINT32 *)(RomGame_D + 4) );
			Sh2SetVBR(0x06000000);
		}
	}

	// the bios, not run here, purges the cache and turns it on
	Sh2WriteByte(0xfffffe92, 0x11);

	if (cps3_dip & 0x80) {
		EEPROM[0x11] = 0x100 + (EEPROM[0x11] & 0xff);
		EEPROM[0x29] = 0x100 + (EEPROM[0x29] & 0xff);
	} else {
		EEPROM[0x11] = 0x000 + (EEPROM[0x11] & 0xff);
		EEPROM[0x29] = 0x000 + (EEPROM[0x29] & 0xff);
	}

	ss_bank_base = 0;
	ss_pal_base = 0;

	cram_bank = 0;
	cps3_current_eeprom_read = 0;
	gfxflash_bank = 0;

	paldma_source = 0;
	paldma_dest = 0;
	paldma_fade = 0;
	paldma_length = 0;

	chardma_source = 0;
	chardma_table_address = 0;

	dma_status = 0;
	dma_end[0] = dma_end[1] = 0;
	dma_timer = -1;
	cps_int10_cnt = 0;

	spritelist_dma = 0;
	spritelist_dma_prev = 0;

	cps3SndReset();

	cps3_reset = 0;

	nExtraCycles = 0;

	clear_opposite.reset();

	HiscoreReset();

	return 0;
}

static void be_to_le(UINT8 * p, INT32 size)
{
	UINT8 c;
	for(INT32 i=0; i<size; i+=4, p+=4) {
		c = *(p+0);	*(p+0) = *(p+3);	*(p+3) = c;
		c = *(p+1);	*(p+1) = *(p+2);	*(p+2) = c;
	}
}

// cpu cycles measured on hardware (issue #3014), per 16-bit access except for the 32-bit program flash. a video
// capture of the real board between two rounds of sfiii3 gives the same number of frames
static void cps3_sh2_timings()
{
	static const struct { UINT32 start, end; INT32 read, burst, write, split; } area[] = {
		{ 0x00000000, 0x0007ffff, 14, 14, 14, 3 },	// bios, 8-bit
		{ 0x02000000, 0x03ffffff,  5,  4,  4, 3 },	// work ram
		{ 0x04000000, 0x0407ffff, 10, 10, 10, 3 },	// sprite ram
		{ 0x04080000, 0x040bffff,  9,  9,  7, 3 },	// palette ram
		{ 0x040c0000, 0x040fffff,  5,  5,  5, 3 },	// video and sound registers
		{ 0x04100000, 0x04ffffff, 20, 20, 20, 3 },	// character ram and graphics flash windows
		{ 0x05000000, 0x0503ffff,  5,  5,  5, 3 },	// i/o
		{ 0x05040000, 0x0505ffff, 19, 19, 17, 3 },	// score screen ram, 8-bit
		{ 0x05060000, 0x05ffffff,  5,  5,  5, 3 },	// i/o
		{ 0x06000000, 0x07ffffff,  5,  5,  5, 0 },	// program flash
	};

	Sh2SetCacheEmulation(0, 1);
	Sh2SetCacheOpcodeMap(0, 1);
	Sh2SetPipelineTiming(0, 1);

	for (UINT32 i = 0; i < sizeof(area) / sizeof(area[0]); i++) {
		Sh2SetWaitStates(0, area[i].start, area[i].end, area[i].read, area[i].burst, area[i].write);
		Sh2SetBusSplit(0, area[i].start, area[i].end, area[i].split);
	}
}

INT32 cps3Init()
{
	INT32 nRet, ii, offset;
	struct BurnRomInfo pri;

	BurnSetRefreshRate(59.59949);

	// calc graphic and sound roms size
	ii = 0; cps3_data_rom_size = 0;
	while (BurnDrvGetRomInfo(&pri, ii) == 0) {
		if (pri.nType & (BRF_GRA | BRF_SND))
			cps3_data_rom_size += pri.nLen;
		ii++;
	}
	
	// CHD games 
	if (cps3_data_rom_size == 0) cps3_data_rom_size = 0x5000000;	
	
	Mem = NULL;
	MemIndex();
	INT32 nLen = MemEnd - (UINT8 *)0;
	if ((Mem = (UINT8 *)BurnMalloc(nLen)) == NULL) return 1;
	memset(Mem, 0, nLen);										// blank all memory
	MemIndex();
	SprList[0] = 0x80000000;
	
	// load and decode bios roms
	ii = 0; offset = 0;
	while (BurnDrvGetRomInfo(&pri, ii) == 0) {
		if (pri.nType & BRF_BIOS) {
			nRet = BurnLoadRom(RomBios + offset, ii, 1); 
			if (nRet != 0) return 1;
			offset += pri.nLen;
		}
		ii++;
	}

#ifdef LSB_FIRST
	be_to_le( RomBios, 0x080000 );
#else
	cps3_region_address ^= 0x03;
#endif
	cps3_decrypt_bios();

	// load and decode sh-2 program roms
	ii = 0;	offset = 0;
	while (BurnDrvGetRomInfo(&pri, ii) == 0) {
		if (pri.nType & BRF_PRG) {
			if (pri.nLen == 0x800000) // sfiii4n
			{
				nRet = BurnLoadRom(RomGame + offset, ii, 1); if (nRet != 0) return 1;
				offset += pri.nLen;
				ii++;
			}
			else
			{
				nRet = BurnLoadRom(RomGame + offset + 0, ii + 0, 4); if (nRet != 0) return 1;
				nRet = BurnLoadRom(RomGame + offset + 1, ii + 1, 4); if (nRet != 0) return 1;
				nRet = BurnLoadRom(RomGame + offset + 2, ii + 2, 4); if (nRet != 0) return 1;
				nRet = BurnLoadRom(RomGame + offset + 3, ii + 3, 4); if (nRet != 0) return 1;
				offset += pri.nLen * 4;
				ii += 4;
			}
		} else {
			ii++;
		}
	}
#ifdef LSB_FIRST
	be_to_le( RomGame, 0x1000000 );
#endif
	cps3_decrypt_game();
	
	// load graphic and sound roms
	ii = 0;	offset = 0;
	while (BurnDrvGetRomInfo(&pri, ii) == 0) {
		if (pri.nType & (BRF_GRA | BRF_SND)) {
			if (pri.nLen == 0x800000) // sfiii4n
			{
				BurnLoadRom(RomUser + offset, ii, 1);
				offset += pri.nLen;
				ii++;
			}
			else
			{
				BurnLoadRom(RomUser + offset + 0, ii + 0, 2);
				BurnLoadRom(RomUser + offset + 1, ii + 1, 2);
				offset += pri.nLen * 2;
				ii += 2;
			}
		} else {
			ii++;
		}
	}

	{
		Sh2Init(1);
		Sh2Open(0);
		cps3_sh2_timings();

		// Map sh-2 memory:
		Sh2MapMemory(RomBios,		0x00000000, 0x0007ffff, MAP_ROM);	// BIOS
		Sh2MapMemory(RamMain,		0x02000000, 0x0207ffff, MAP_RAM);	// Main RAM
		Sh2MapMemory((UINT8 *) RamSpr,	0x04000000, 0x0407ffff, MAP_RAM);
//		Sh2MapMemory(RamCRam,		0x04100000, 0x041fffff, MAP_RAM);	// map this while reset
//		Sh2MapMemory(RamGfx,		0x04200000, 0x043fffff, MAP_WRITE);
		Sh2MapMemory((UINT8 *) RamSS,	0x05040000, 0x0504ffff, MAP_RAM);	// 'SS' RAM (Score Screen) (text tilemap + toles)
		
		Sh2SetReadByteHandler (0, cps3ReadByte);
		Sh2SetReadWordHandler (0, cps3ReadWord);
		Sh2SetReadLongHandler (0, cps3ReadLong);
		Sh2SetWriteByteHandler(0, cps3WriteByte);
		Sh2SetWriteWordHandler(0, cps3WriteWord);
		Sh2SetWriteLongHandler(0, cps3WriteLong);

		Sh2MapMemory(RamC000_D,		0xc0000000, 0xc00003ff, MAP_FETCH);	// Executes code from here
		Sh2MapMemory(RamC000,		0xc0000000, 0xc00003ff, MAP_READ);
		Sh2MapHandler(1,		0xc0000000, 0xc00003ff, MAP_WRITE);

		Sh2SetWriteByteHandler(1, cps3C0WriteByte);
		Sh2SetWriteWordHandler(1, cps3C0WriteWord);
		Sh2SetWriteLongHandler(1, cps3C0WriteLong);

		if ((!BurnDrvGetHardwareCode()) & HARDWARE_CAPCOM_CPS3_NO_CD) 
		{
			if (cps3_isSpecial) {
				Sh2MapMemory(RomGame,	0x06000000, 0x06ffffff, MAP_READ);	// Decrypted SH2 Code
				Sh2MapMemory(RomGame_D,	0x06000000, 0x06ffffff, MAP_FETCH);	// Decrypted SH2 Code
			} else {
				Sh2MapMemory(RomGame_D,	0x06000000, 0x06ffffff, MAP_READ | MAP_FETCH);	// Decrypted SH2 Code
			}
		} else {
			Sh2MapMemory(RomGame_D,		0x06000000, 0x06ffffff, MAP_FETCH);	// Decrypted SH2 Code
			Sh2MapHandler(2,		0x06000000, 0x06ffffff, MAP_READ | MAP_WRITE);

			if (cps3_isSpecial) {
				Sh2SetReadByteHandler (2, cps3RomReadByteSpe);
				Sh2SetReadWordHandler (2, cps3RomReadWordSpe);
				Sh2SetReadLongHandler (2, cps3RomReadLongSpe);
				Sh2SetWriteByteHandler(2, cps3RomWriteByte);
				Sh2SetWriteWordHandler(2, cps3RomWriteWord);
				Sh2SetWriteLongHandler(2, cps3RomWriteLong);
			} else {
				Sh2SetReadByteHandler (2, cps3RomReadByte);
				Sh2SetReadWordHandler (2, cps3RomReadWord);
				Sh2SetReadLongHandler (2, cps3RomReadLong);
				Sh2SetWriteByteHandler(2, cps3RomWriteByte);
				Sh2SetWriteWordHandler(2, cps3RomWriteWord);
				Sh2SetWriteLongHandler(2, cps3RomWriteLong);
			}
		}

		Sh2MapHandler(3,			0x040e0000, 0x040e02ff, MAP_RAM);
		Sh2SetReadByteHandler (3, cps3SndReadByte);
		Sh2SetReadWordHandler (3, cps3SndReadWord);
		Sh2SetReadLongHandler (3, cps3SndReadLong);
		Sh2SetWriteByteHandler(3, cps3SndWriteByte);
		Sh2SetWriteWordHandler(3, cps3SndWriteWord);
		Sh2SetWriteLongHandler(3, cps3SndWriteLong);
		
		Sh2MapMemory((UINT8 *)RamPal,		0x04080000, 0x040bffff, MAP_READ);	// 16bit BE Colors
		Sh2MapHandler(4,			0x04080000, 0x040bffff, MAP_WRITE);

		Sh2SetReadByteHandler (4, cps3VidReadByte);
		Sh2SetReadWordHandler (4, cps3VidReadWord);
		Sh2SetReadLongHandler (4, cps3VidReadLong);
		Sh2SetWriteByteHandler(4, cps3VidWriteByte);
		Sh2SetWriteWordHandler(4, cps3VidWriteWord);
		Sh2SetWriteLongHandler(4, cps3VidWriteLong);

		// install speedup read handler
		Sh2SetReadByteHandler (5, cps3RamReadByte);
		Sh2SetReadWordHandler (5, cps3RamReadWord);
		Sh2SetReadLongHandler (5, cps3RamReadLong);
		cps3_set_timings(0);

	}
	
	BurnDrvGetVisibleSize(&cps3_gfx_width, &cps3_gfx_height);	
	RamScreen	+= (512 * 2) * 16 + 16; // safe draw	
	cps3SndInit(RomUser);
	cps3SndSetRoute(BURN_SND_CPS3SND_ROUTE_1, 1.00, BURN_SND_ROUTE_LEFT);
	cps3SndSetRoute(BURN_SND_CPS3SND_ROUTE_2, 1.00, BURN_SND_ROUTE_RIGHT);
	
	pBurnDrvPalette = (UINT32*)Cps3CurPal;
		
	Cps3Reset();
	return 0;
}

INT32 cps3Exit()
{
	bprintf(0, _T("CPS-3 Driver exit....\n"));
	Sh2Exit();
	
	BurnFree(Mem);

	cps3SndExit();	
	
	return 0;
}


#if BE_GFX_CRAM
#define CRAM_PIXEL(x)	(x)
#else
#define CRAM_PIXEL(x)	((x) ^ 3)
#endif

// Tiles the chip can fetch per line. Each tilemap uses one more slot than its width in tiles
#define LINE_TILES		159
// Records the internal sprite list can hold
#define LIST_RECORDS	1023

static INT32 line_sprites[224];	// line seen by the sprites, for each line of the screen (whole screen zoom)
static INT32 line_tilemaps[224];	// same for the tilemaps
static INT32 line_tiles[224];		// tiles fetched so far on each line of the screen
static INT32 screen_zoomed;

// Width on screen of one column of tiles : the counter is 5 bits wide, 0 meaning 32,
// and a column of 64 pixels or more is drawn as one of 32 without its last pixel
static inline INT32 cps3_column_width(INT32 column, INT32 columns, INT32 width, INT32 &scale)
{
	INT32 size = ((column + 1) * width) / columns - (column * width) / columns;

	if (size >= 64) {
		scale = 32;
		return 31;
	}
	scale = ((size - 1) & 31) + 1;
	return scale;
}

static inline INT32 cps3_blank_line(const UINT8 *source)
{
	const UINT32 *p = (const UINT32 *)source;
	return (p[0] | p[1] | p[2] | p[3]) == 0;
}

static void cps3_draw_sprite(UINT32 tileno, INT32 columns, INT32 rows, UINT32 pal, INT32 bpp6, INT32 blend, INT32 flipx, INT32 flipy, INT32 sx, INT32 sy, INT32 width, INT32 height)
{
	INT32 first = 0, last = 224;
	if (!screen_zoomed) {
		if (sy > 0) first = sy;
		if (sy + height < 224) last = sy + height;
	}

	INT32 column_x[8], column_size[8], column_scale[8];
	for (INT32 i = 0, x = sx; i < columns; i++) {
		column_x[i] = x;
		column_size[i] = cps3_column_width(i, columns, width, column_scale[i]);
		x += column_size[i];
	}

	pal <<= bpp6 ? 6 : 8;
	UINT32 mask = bpp6 ? 0x3f : 0xff;
	INT32 mirror = flipx ? 15 : 0;

	for (INT32 line = first; line < last; line++) {
		INT32 y = line_sprites[line] - sy;
		if (y < 0 || y >= height) continue;

		INT32 visible = LINE_TILES - line_tiles[line];
		line_tiles[line] += columns;
		if (visible > columns) visible = columns;

		if (height != rows * 16) y = (rows * 8 * (y * 2 + 1)) / height;
		if (flipy) y = rows * 16 - 1 - y;

		UINT8 *base = (UINT8 *)RamCRam + ((y & 15) << 4);

		for (INT32 i = 0; i < visible; i++) {
			INT32 size = column_size[i];
			if (column_x[i] > cps3_gfx_max_x || column_x[i] + size <= 0) continue;

			INT32 column = flipx ? columns - 1 - i : i;
			UINT8 *source = base + (((tileno + (y >> 4) + column * rows) & 0x7fff) << 8);
			if (cps3_blank_line(source)) continue;

			UINT32 *dest = RamScreen + line * 1024 + column_x[i];

			// blending replaces the upper bits of the color index, and doesn't show over the backdrop
#define DRAW_PIXELS(count, pixel)																					\
			if (!blend) {																							\
				for (INT32 x = 0; x < count; x++) {																	\
					UINT32 c = source[CRAM_PIXEL((pixel) ^ mirror)] & mask;											\
					if (c) dest[x] = pal | c;																		\
				}																									\
			} else if (bpp6) {																						\
				for (INT32 x = 0; x < count; x++) {																	\
					UINT32 c = source[CRAM_PIXEL((pixel) ^ mirror)] & 0xf;											\
					if (c && dest[x]) dest[x] = (dest[x] & 0x1fff) | (c << 13);										\
				}																									\
			} else {																								\
				for (INT32 x = 0; x < count; x++) {																	\
					UINT32 c = source[CRAM_PIXEL((pixel) ^ mirror)];												\
					if (c && dest[x]) dest[x] = (dest[x] & 0x7fff) | ((c & 1) << 15) | ((pal & 0x100) << 8);		\
				}																									\
			}

			if (size == 16) {
				DRAW_PIXELS(16, x)
			} else {
				INT32 scale = column_scale[i];
				DRAW_PIXELS(size, (x * 16 + 8) / scale)
			}
#undef DRAW_PIXELS
		}
	}
}

static void cps3_draw_tilemap_line(INT32 line, UINT32 *regs)
{
	UINT32 control = regs[1];
	if (~control & 0x8000) return;

	INT32 columns = ((control >> 16) & 0x3ff) + 1;
	INT32 visible = LINE_TILES - line_tiles[line];
	line_tiles[line] += columns + 1;

	INT32 scrollx = regs[0] >> 16;
	INT32 y = (line_tilemaps[line] + 4 + (regs[0] & 0xffff)) & 0x3ff;
	UINT32 table = 0;

	if (control & 0x6000) table = RamSpr[((regs[2] & 0x7f000000) >> 14) + ((y + 16) & 0x3ff)];
	if (control & 0x4000) { // test case: sfiii Ryu's stage 2nd round floor
		INT32 linescroll = (table >> 16) & 0x3ff;
		scrollx += (control & 0x1000) ? -linescroll : linescroll;
	}

	INT32 zoomed = control & 0x2000;
	if (!zoomed) {
		// the registers can ask for less columns than there is on screen
		if (visible > (cps3_gfx_max_x / 16) + 2) visible = (cps3_gfx_max_x / 16) + 2;
	} else if (visible > columns) visible = columns;

	UINT32 *map = RamSpr + ((regs[2] & 0x007f0000) >> 6) + (((y >> 4) + 1) & 63) * 64;
	UINT32 *dest = RamScreen + line * 1024;
	INT32 x = -(scrollx & 15);

	for (INT32 i = 0; i < visible && x <= cps3_gfx_max_x; i++) {
		UINT32 dat = map[(i + (scrollx >> 4)) & 63];
		INT32 bpp6 = dat & 0x0200;
		INT32 flipx = (dat & 0x1000) ? 15 : 0;
		INT32 flipy = (dat & 0x0800) ? 15 : 0;
		UINT32 pal = (dat & 0x1ff) << (bpp6 ? 6 : 8);
		UINT8 mask = bpp6 ? 0x3f : 0xff;
		UINT8 *source = (UINT8 *)RamCRam + ((dat >> 17) << 8) + (((y & 15) ^ flipy) << 4);

		if (!zoomed) {
			if (!cps3_blank_line(source)) for (INT32 j = 0; j < 16; j++) {
				UINT8 c = source[CRAM_PIXEL(j ^ flipx)] & mask;
				if (c) dest[x + j] = pal | c;
			}
			x += 16;
		} else {
			INT32 scale;
			INT32 size = cps3_column_width(i, columns, (table & 0xffff) + 1, scale);
			for (INT32 j = 0; j < size; j++, x++) {
				if (x < 0 || x > cps3_gfx_max_x) continue;
				UINT8 c = source[CRAM_PIXEL(((j * 16 + 8) / scale) ^ flipx)] & mask;
				if (c) dest[x] = pal | c;
			}
		}
	}
}

static void cps3_draw_list()
{
	static const INT32 tile_count[4] = { 8, 1, 2, 4 };

	UINT32 *list = (cps3_fake_dip & 1 ? RamSpr : SprList);
	INT32 records = 0;

	for (INT32 i = 0; i < 0x2000 / 4; i += 4) {
		if (list[i] & 0x80000000) break;

		UINT32 header = list[i + 2];
		UINT32 gscroll = RamVRegBuf[(list[i] >> 28) & 7];
		INT32 length = (list[i] >> 16) & 0x1ff;
		UINT32 *record = list + ((list[i] & 0x7ff0) << 2);

		for (; length > 0; length--, record += 4) {
			if (record + 4 > list + 0x80000 / 4 || ++records > LIST_RECORDS) return;

			UINT32 tile = record[0];
			UINT32 size = record[2];
			INT32 columns = tile_count[size & 3];
			INT32 rows = tile_count[(size >> 2) & 3];
			INT32 width = ((size >> 16) & 0x7f) + 1;
			INT32 height = ((size >> 24) & 0x7f) + 1;

			if ((size & 3) == 0) {
				if ((size & 0x0c) == 0 || (~nBurnLayer & 1)) continue;

				INT32 y = -(INT32)((record[1] & 0x3ff) + (gscroll & 0x3ff)) - 19;
				for (INT32 line = 0; line < 224; line++) {
					if (((line_sprites[line] - y) & 0x3ff) < height)
						cps3_draw_tilemap_line(line, RamVReg + 8 + ((size >> 4) & 3) * 4);
				}
				continue;
			}

			if (~nSpriteEnable & 1) continue;

			INT32 x = ((list[i + 1] + record[1] + gscroll) >> 16) & 0x3ff;
			INT32 y = -(INT32)((list[i + 1] & 0x3ff) + (record[1] & 0x3ff) + (gscroll & 0x3ff)) - 19;

			// the position is either the one of the corner or the one of the center
			if (size & 0x0100) x -= (width - 1) / 2;
			if (size & 0x0200) y -= (height - 1) / 2;

			x &= 0x3ff;
			y &= 0x3ff;
			if (x & 0x200) x -= 0x400;
			if (y & 0x200) y -= 0x400;

			if (rows == 1) height = ((height - 1) & 31) + 1;

			cps3_draw_sprite((tile >> 17) & ~(columns * rows - 1), columns, rows,
				((header & 0x20000000) ? (header >> 16) : tile) & 0x1ff,
				((header & 0x40000000) ? (header >> 16) : tile) & 0x200,
				(header & 0x04000000) | (tile & 0x0400),
				((header >> 28) ^ (tile >> 12)) & 1, ((header >> 27) ^ (tile >> 11)) & 1,
				x, y, width, height);
		}
	}
}

static void cps3_draw_text()
{
	// bank select? (sfiii2 intro)
	UINT32 *map = RamSS + ((ss_bank_base & 0x01000000) ? 0x0000 : 0x0800);

	for (INT32 line = 0; line < 224; line++) {
		// 'combo meter' in JoJo games uses rowscroll
		INT32 scroll = (RamSS[((line - 1) & 0x1ff) + 0x4000 / 4] >> 16) & 0x1ff;
		UINT16 *dest = (UINT16 *)pBurnDraw + line * cps3_gfx_width;
		UINT32 blank = ~0;	// last tile found empty on this line, most of the layer uses the same one

		for (INT32 x = -(scroll & 7), column = scroll >> 3; x < cps3_gfx_width; x += 8, column++) {
			UINT32 dat = map[(line / 8) * 64 + (column & 63)];
			if ((dat & 0x01ff0040) == blank) continue;

			INT32 flipx = (dat & 0x0080) ? 7 : 0;
			INT32 flipy = (dat & 0x0040) ? 7 : 0;
			UINT32 *source = RamSS + (0x200 + ((dat >> 16) & 0x1ff)) * 16 + ((line & 7) ^ flipy) * 2;

			// only the odd bytes exist, each one holds 2 pixels
			UINT32 pixels = ((source[0] & 0x00ff0000) << 8) | ((source[0] & 0x000000ff) << 16) | ((source[1] & 0x00ff0000) >> 8) | (source[1] & 0x000000ff);
			if (pixels == 0) {
				blank = dat & 0x01ff0040;
				continue;
			}

			UINT16 *color = Cps3CurPal + ((((dat & 0x3f) >> 1) + (ss_pal_base << 5)) << 4);

			for (INT32 i = 0; i < 8; i++) {
				if (x + i < 0 || x + i >= cps3_gfx_width) continue;
				INT32 c = (pixels >> (((i ^ flipx) ^ 6) << 2)) & 0xf;
				if (c) dest[x + i] = color[c];
			}
		}
	}
}

INT32 DrvCps3Draw()
{
	UINT32 zoomx = RamVReg[ 6 * 4 + 3 ] & 0xff;
	UINT32 zoomy = RamVReg[ 7 * 4 + 3 ] & 0xff;
	UINT32 fullscreenzoomwidecheck = RamVReg[6 * 4 + 1];

	BurnDrvGetVisibleSize(&cps3_gfx_width, &cps3_gfx_height);

	if (((fullscreenzoomwidecheck & 0xffff0000) >> 16) == 0x0265 || strcmp(BurnDrvGetTextA(DRV_NAME), "sfiii3ws") == 0)
	{
		INT32 Width, Height;
		BurnDrvGetVisibleSize(&Width, &Height);
		
		if (Width != 496) {
			BurnDrvSetVisibleSize(496, 224);
			BurnDrvSetAspect(16, 9);
			ReinitialiseVideo();
			return 1;
		}
	} else {
		INT32 Width, Height;
		BurnDrvGetVisibleSize(&Width, &Height);
		
		if (Width != 384) {
			BurnDrvSetVisibleSize(384, 224);
			BurnDrvSetAspect(4, 3);
			ReinitialiseVideo();
			return 1;
		}
	}
	
	if (zoomx > 0x80) zoomx = 0x80;
	if (zoomy > 0x80) zoomy = 0x80;

	cps3_gfx_max_x = ((cps3_gfx_width * zoomx) >> 6) - 1;	// 384 ( 496 for SFIII2 Only)
	if (cps3_gfx_max_x < 0) cps3_gfx_max_x = 0;
	screen_zoomed = (zoomy != 0x40);

	// The lines are counted from the top of the back porch, not from the first visible one
	for (INT32 line = 0; line < 224; line++) {
		line_sprites[line] = (((line + 19) * zoomy) >> 6) - 19;
		line_tilemaps[line] = (((line + 20) * zoomy) >> 6) - 20;
		line_tiles[line] = 0;
	}

	if (nBurnLayer & 1)
	{
		for (INT32 line = 0; line < 224; line++)
			memset(RamScreen + line * 1024, 0, (cps3_gfx_max_x + 1) * sizeof(INT32));
	}
	else
	{
		Cps3CurPal[0x20000] = BurnHighCol(0xff, 0x00, 0xff, 0);

		for (INT32 i = 0; i < 1024 * 224; i++) {
			RamScreen[i] = 0x20000;
		}
	}

	cps3_draw_list();

	UINT16 *dest = (UINT16 *)pBurnDraw;
	for (INT32 line = 0; line < 224; line++) {
		UINT32 *source = RamScreen + line * 1024;
		if (zoomx == 0x40) {
			for (INT32 x = 0; x < cps3_gfx_width; x++) *dest++ = Cps3CurPal[source[x]];
		} else {
			for (INT32 x = 0; x < cps3_gfx_width; x++) *dest++ = Cps3CurPal[source[(x * zoomx) >> 6]];
		}
	}

	if (nBurnLayer & 2) cps3_draw_text();

	return 0;
}

// the games wait for the interrupts in their task scheduler. when no game task can run, its turns are all identical
// until the next event: whole turns are skipped, so that the interrupts come at the same point of the loop as when
// every turn is run
static const struct IdleLoop {
	UINT32 code;				// identifies the scheduler, cps3_speedup_code_address
	UINT32 turns;				// address of the pointer to its counter of turns
	INT32 cycles;				// more than a turn with nothing to do
	INT32 tasks, size, loader;	// the loader task is always ready
	INT32 offset;				// first task, from cps3_speedup_ram_address
	UINT32 states;				// bit mask, states of a waiting task
} idle_loops[] = {
	{ 0x06000884, 0x000914, 1200,  8, 0x0040,  5,    0, 0x23 },	// sfiii, sfiii2, sfiii3
	{ 0x0600065c, 0x000630, 2000,  8, 0x1104,  3,    0, 0x09 },	// jojo, jojoba
	{ 0x0600194e, 0x001914, 2000, 24, 0x0040, -1, 0xc0, 0x23 },	// redearth
};

#define IDLE_STEP	1024	// cycles between two checks

static INT32 cps3_tasks_waiting(const IdleLoop *loop)
{
	UINT32 addr = (cps3_speedup_ram_address & 0x7ffff) - loop->offset;

	for (INT32 i = 0; i < loop->tasks; i++, addr += loop->size) {
		// big endian: the byte at addr is the top one of the longword, jojo has longwords
		UINT32 state = *(UINT32 *)(RamMain + addr);
		if (loop->size == 0x40) state >>= 24;
		if (i != loop->loader && (state > 31 || (loop->states & (1 << state)) == 0)) return 0;
	}

	return 1;
}

// measures three turns, skips the next ones when they have the same length
static void cps3_skip_turns(const IdleLoop *loop, INT32 end)
{
	UINT32 addr = *(UINT32 *)((cps3_isSpecial ? RomGame : RomGame_D) + loop->turns);
	if ((addr & 0xfff80003) != 0x02000000) return;

	UINT32 *counter = (UINT32 *)(RamMain + (addr & 0x7ffff));
	UINT32 last = *counter;
	INT32 status = dma_status;
	INT32 start = Sh2TotalCycles();
	INT32 length = 0;

	for (INT32 turn = 0; turn < 4; ) {
		Sh2Run(1);

		INT32 now = Sh2TotalCycles();
		if (now >= end || dma_status != status || now - start > loop->cycles) return;
		if (*counter == last) continue;
		if (*counter != last + 1) return;

		if (turn >= 2 && now - start != length) return;
		length = now - start;
		start = now;
		last++;
		turn++;
	}

	if (cps3_tasks_waiting(loop)) *counter += Sh2SkipLoop(length, end);
}

static void cps3_run(INT32 cycles)
{
	const IdleLoop *loop = NULL;

	for (UINT32 i = 0; i < sizeof(idle_loops) / sizeof(idle_loops[0]); i++) {
		if (idle_loops[i].code == cps3_speedup_code_address) loop = &idle_loops[i];
	}

	if (loop == NULL) {
		Sh2Run(cycles);
		return;
	}

	INT32 end = Sh2TotalCycles() + cycles;
	INT32 status = dma_status;

	while (dma_status == status) {	// a dma was started: back to the frame loop
		INT32 step = end - Sh2TotalCycles();
		if (step <= 0) break;

		INT32 max_step = IDLE_STEP;

		if (step > loop->cycles * 6 && cps3_tasks_waiting(loop)) {
			cps3_skip_turns(loop, end);
			step = end - Sh2TotalCycles();
			if (step <= 0 || dma_status != status) break;
			max_step = loop->cycles * 2;
		}

		Sh2Run((step > max_step) ? max_step : step);
	}
}

static void cps3_run_timing(INT32 nCyclesTotal)
{
	INT32 refresh = 0;

	for (;;) {
		INT32 now = Sh2TotalCycles();
		INT32 next = nCyclesTotal;

		for (INT32 i = 0; i < 2; i++) {
			if (dma_end[i] == 0) continue;
			if (now >= dma_end[i]) {
				dma_end[i] = 0;
				dma_status &= ~(i ? DMA_CHARACTER : DMA_PALETTE);
				// overlapping transfers give a single interrupt
				if ((dma_status & (DMA_CHARACTER | DMA_PALETTE)) == 0) Sh2SetIRQLine(10, CPU_IRQSTATUS_ACK);
			} else if (dma_end[i] < next) {
				next = dma_end[i];
			}
		}

		if (now >= nCyclesTotal) break;

		if (refresh < REFRESH_PARTS) {
			INT32 slot = (INT32)((double)nCyclesTotal * (refresh + 0.5) / REFRESH_PARTS);
			if (now >= slot) {
				Sh2Idle((INT32)(nCyclesTotal * REFRESH_RATE / REFRESH_PARTS));
				refresh++;
				continue;
			}
			if (slot < next) next = slot;
		}

		cps3_run(next - now);
	}
}

static void cps3_run_fast(INT32 nCyclesTotal)
{
	INT32 nInterleave = 4;

	for (INT32 i = 0; i < nInterleave; i++) {
		do {
			if (dma_timer > 0) {
				Sh2Run(dma_timer);
				dma_timer = -1;
				dma_status = 0;
				Sh2SetIRQLine(10, CPU_IRQSTATUS_ACK);
			}
			INT32 cycles = (INT32)((INT64)nCyclesTotal * (i + 1) / nInterleave) - Sh2TotalCycles();
			if (cycles > 0) Sh2Run(cycles);
		} while (dma_timer != -1);

		if (cps_int10_cnt >= 2) {
			cps_int10_cnt = 0;
			Sh2SetIRQLine(10, CPU_IRQSTATUS_ACK);
		} else cps_int10_cnt++;
	}
}

INT32 cps3Frame()
{
	// feels a bit hacky, and sfiii2 can change mode without resetting through its service menu,
	// so maybe there is a better way to do this ?
	// sfiii3 got that mode too, but it's heavily glitched so let's keep it hidden -barbudreadmon
	if ( cps3_region_address ) {
		if ((cps3_dip&0x80) == 0x80 && (RomBios[cps3_region_address]&0x80) != 0x80) {
			cps3_reset = 1;
			RomBios[cps3_region_address] |= 0x80;
		}
		else if ((cps3_dip&0x80) != 0x80 && (RomBios[cps3_region_address]&0x80) == 0x80) {
			cps3_reset = 1;
			RomBios[cps3_region_address] &= ~0x80;
		}
	}

	if (sh7604_timing != ((cps3_fake_dip >> 1) & 1))
		cps3_set_timings((cps3_fake_dip >> 1) & 1);

	if (cps3_reset)
		Cps3Reset();
		
	if (cps3_palette_change) {
		for(INT32 i=0;i<0x0020000;i++) {
#ifdef LSB_FIRST
			Cps3CurPal[i] = cps3_get_color(RamPal[i ^ 1]);
#else
			Cps3CurPal[i] = cps3_get_color(RamPal[i]);
#endif
		}
		cps3_palette_change = 0;
	}

//	EEPROM[0x11] = 0x100 + (EEPROM[0x11] & 0xff);
//	EEPROM[0x29] = 0x100 + (EEPROM[0x29] & 0xff);

	Cps3Input[0] = 0;
	Cps3Input[1] = 0;
	//Cps3Input[2] = 0;
	Cps3Input[3] = 0;
	for (INT32 i=0; i<16; i++) {
		Cps3Input[0] |= (Cps3But1[i] & 1) << i;
		Cps3Input[1] |= (Cps3But2[i] & 1) << i;
		Cps3Input[3] |= (Cps3But3[i] & 1) << i;
	}

	// Hack to press all three attack buttons with one button
	if (strncmp(BurnDrvGetTextA(DRV_NAME), "jojo", 4) == 0) {
		if (Cps3Input[3] & (1 << 2)) { // p1 'all attacks' button
			Cps3Input[3] &= ~(1 << 2); // clear 'all attacks' button
			Cps3Input[0] |= (1 << 4) | (1 << 5) | (1 << 6); // press Weak, Medium, and Strong attack buttons
		}
		
		if (Cps3Input[3] & (1 << 5)) { // p2 'all attacks' button
			Cps3Input[3] &= ~(1 << 5); // clear 'all attacks' button
			Cps3Input[0] |= (1 << 12) | (1 << 13) | (1 << 14); // press Weak, Medium, and Strong attack buttons
		}
	}

	// Clear Opposites
	clear_opposite.check(0, Cps3Input[0], 0x0001, 0x0002, 0x0004, 0x0008, nSocd[0]);
	clear_opposite.check(1, Cps3Input[0], 0x0100, 0x0200, 0x0400, 0x0800, nSocd[1]);

	Sh2NewFrame();

	INT32 nCyclesTotal = (INT32)((double)CPS3_CPU_CLOCK * 100 / nBurnFPS);

	Sh2Idle(nExtraCycles);

	if (sh7604_timing) cps3_run_timing(nCyclesTotal);
	else cps3_run_fast(nCyclesTotal);

	Sh2SetIRQLine(12, CPU_IRQSTATUS_ACK);

	nExtraCycles = Sh2TotalCycles() - nCyclesTotal;

	for (INT32 i = 0; i < 2; i++) {
		if (dma_end[i]) dma_end[i] -= nCyclesTotal;
	}

	cps3SndUpdate();

	if (pBurnDraw) DrvCps3Draw();

	return 0;
}

INT32 cps3Scan(INT32 nAction, INT32 *pnMin)
{
	if (pnMin) *pnMin =  0x029672;

	struct BurnArea ba;
	
	if (nAction & ACB_NVRAM) {
		// Save EEPROM configuration
		ba.Data		= EEPROM;
		ba.nLen		= 0x0000100 * sizeof(UINT16);
		ba.nAddress = 0;
		ba.szName	= "EEPROM RAM";
		BurnAcb(&ba);
	}
	
	if (nAction & ACB_MEMORY_RAM) {
		
		ba.Data		= RamMain;
		ba.nLen		= 0x0080000;
		ba.nAddress = 0;
		ba.szName	= "Main RAM";
		BurnAcb(&ba);

		ba.Data		= RamSpr;
		ba.nLen		= (0x0080000/4) * sizeof(UINT32);
		ba.nAddress = 0;
		ba.szName	= "Sprite RAM";
		BurnAcb(&ba);

		ba.Data		= SprList;
		ba.nLen		= (0x0080000/4) * sizeof(UINT32);
		ba.nAddress = 0;
		ba.szName	= "Sprite List";
		BurnAcb(&ba);

		ba.Data		= RamSS;
		ba.nLen		= 0x0004000 * sizeof(UINT32);
		ba.nAddress = 0;
		ba.szName	= "Char ROM";
		BurnAcb(&ba);
		
		ba.Data		= RamVReg;
		ba.nLen		= 0x0000040 * sizeof(UINT32);
		ba.nAddress = 0;
		ba.szName	= "Video REG";
		BurnAcb(&ba);

		ba.Data		= RamVRegBuf;
		ba.nLen		= 0x0000040 * sizeof(UINT32);
		ba.nAddress = 0;
		ba.szName	= "Video REG_BUF";
		BurnAcb(&ba);
		
		ba.Data		= RamC000;
		ba.nLen		= 0x0000400 * 2; // includes _D (!)
		ba.nAddress = 0;
		ba.szName	= "RAM C000";
		BurnAcb(&ba);
		
		ba.Data		= RamPal;
		ba.nLen		= 0x0020000 * sizeof(UINT16);
		ba.nAddress = 0;
		ba.szName	= "Palette";
		BurnAcb(&ba);

		if (~nAction & ACB_NET_OPT && ~nAction & ACB_RUNAHEAD) {
			ba.Data		= RamCRam;
			ba.nLen		= 0x0200000 * sizeof(UINT32);
			ba.nAddress = 0;
			ba.szName	= "Sprite ROM";
			BurnAcb(&ba);
		}

/*		// so huge. need not backup it while NOCD
		// otherwize, need backup gfx also
		ba.Data		= RomGame;
		ba.nLen		= 0x1000000;
		ba.nAddress = 0;
		ba.szName	= "Game ROM";
		BurnAcb(&ba);
*/
	}
	
	if (nAction & ACB_DRIVER_DATA) {
		
		INT32 timing = sh7604_timing;
		SCAN_VAR(timing);
		if (nAction & ACB_WRITE) cps3_set_timings(timing);

		Sh2Scan(nAction);
		cps3SndScan(nAction);

		SCAN_VAR(ss_bank_base);
		SCAN_VAR(ss_pal_base);
		SCAN_VAR(cram_bank);
		SCAN_VAR(cps3_current_eeprom_read);
		SCAN_VAR(gfxflash_bank);

		SCAN_VAR(paldma_source);
		SCAN_VAR(paldma_dest);
		SCAN_VAR(paldma_fade);
		SCAN_VAR(paldma_length);

		SCAN_VAR(chardma_source);
		SCAN_VAR(chardma_table_address);

		SCAN_VAR(spritelist_dma);
		SCAN_VAR(spritelist_dma_prev);

		SCAN_VAR(dma_status);
		SCAN_VAR(dma_end);
		SCAN_VAR(dma_timer);
		SCAN_VAR(cps_int10_cnt);

		SCAN_VAR(main_flash);
		
		SCAN_VAR(last_normal_byte);
		SCAN_VAR(lastb);
		SCAN_VAR(lastb2);
		
		SCAN_VAR(nExtraCycles);

		clear_opposite.scan();

		if (nAction & ACB_WRITE) {
			
			// rebuild current palette
			cps3_palette_change = 1;
			
			// remap RamCRam
			bankswitch_cram();
		}
	}
	
	return 0;
}
