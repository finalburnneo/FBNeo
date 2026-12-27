/*****************************************************************************
 *
 *   Portable Hitachi SH-2 (SH7600 family) emulator
 *
 *   Copyright (c) 2000 Juergen Buchmueller <pullmoll@t-online.de>,
 *   all rights reserved.
 *
 *   - This source code is released as freeware for non-commercial purposes.
 *   - You are free to use and redistribute this code in modified or
 *     unmodified form, provided you list me in the credits.
 *   - If you modify this source code, you must add a notice to each modified
 *     source file that it has been changed.  If you're a nice person, you
 *     will clearly mark each change too.  :)
 *   - If you wish to use this for commercial purposes, please contact me at
 *     pullmoll@t-online.de
 *   - The author of this copywritten work reserves the right to change the
 *     terms of its usage and license at any time, including retroactively
 *   - This entire notice must remain in the source code.
 *
 *  This work is based on <tiraniddo@hotmail.com> C/C++ implementation of
 *  the SH-2 CPU core and was adapted to the MAME CPU core requirements.
 *  Thanks also go to Chuck Mason <chukjr@sundail.net> and Olivier Galibert
 *  <galibert@pobox.com> for letting me peek into their SEMU code :-)
 *
 *****************************************************************************
 *
 *  Port to Finalburn Alpha by OopsWare
 *  http://oopsware.googlepages.com/
 *
 *****************************************************************************/

#include "burnint.h"
#include "sh2_intf.h"
#include <stddef.h>

int has_sh2;

#define BUSY_LOOP_HACKS     0
#define FAST_OP_FETCH		1
#define USE_JUMPTABLE		0

#define SH2_INT_15			15

#ifndef SH2_INLINE
#define	SH2_INLINE inline
#endif

#if FAST_OP_FETCH
	static unsigned char * readop_pr;  // for FAST_OP_FETCH cpu_readop16()

	#define change_pc(newpc)													\
		sh2->pc = (newpc);														\
		readop_pr = pSh2Ext->MemMap[ (sh2->pc >> SH2_SHIFT) + SH2_WADD * 2 ];	\
		pSh2Ext->opbase = readop_pr - (sh2->pc & ~SH2_PAGEM);

#else

	#define change_pc(newpc)	sh2->pc = (newpc);

#endif

#define COMBINE_DATA(varptr)		(*(varptr) = (*(varptr) & mem_mask) | (data & ~mem_mask))



typedef struct
{
	INT32 irq_vector;
	INT32 irq_priority;
} irq_entry;

typedef struct
{
	UINT32	ppc;
	UINT32	pc;
	UINT32	pr;
	UINT32	sr;
	UINT32	gbr, vbr;
	UINT32	mach, macl;
	UINT32	r[16];
	UINT32	ea;
	UINT32	delay;
	UINT32	cpu_off;
	UINT32	dvsr, dvdnth, dvdntl, dvcr;
	UINT32	pending_irq;
	UINT32    test_irq;
	irq_entry     irq_queue[16];

	INT8	irq_line_state[17];
	INT8	irq_line_hold[17];
	UINT32	m[0x200];
	INT8  nmi_line_state;

	UINT16 	frc;
	UINT16 	ocra, ocrb, icr;
	UINT32 	frc_base;

	INT32	frt_input;
	INT32 	internal_irq_level;
	INT32 	internal_irq_vector;

//	emu_timer *timer;
	UINT32 	timer_cycles;
	UINT32 	timer_base;
	INT32   timer_active;
	
//	int     is_slave, cpu_number;
	
	UINT32	cycle_counts; // used internally for timers / sh2_GetTotalCycles()
	UINT32	sh2_cycles_to_run;
	INT32	sh2_icount;
	INT32   sh2_total_cycles; // used externally (drivers/etc)
	INT32   sh2_eat_cycles;
	INT32   end_run;

	int 	(*irq_callback)(int irqline);
} SH2;

static SH2 * sh2;

static UINT32 sh2_GetTotalCycles()
{
	return sh2->cycle_counts + sh2->sh2_cycles_to_run - sh2->sh2_icount;
}

static const int div_tab[4] = { 3, 5, 7, 0 };

enum {
	ICF  = 0x00800000,
	OCFA = 0x00080000,
	OCFB = 0x00040000,
	OVF  = 0x00020000
};

//static TIMER_CALLBACK( sh2_timer_callback );

#define T	0x00000001
#define S	0x00000002
#define I	0x000000f0
#define Q	0x00000100
#define M	0x00000200

#define AM	0xc7ffffff

#define FLAGS	(M|Q|I|S|T)

#define Rn	((opcode>>8)&15)
#define Rm	((opcode>>4)&15)

static UINT32 sh2_internal_r(UINT32 A, UINT32 mask);
static void sh2_internal_w(UINT32 offset, UINT32 data, UINT32 mem_mask);
static void Sh2SetIRQLine_Internal(const int line, int state);

//-- sh2 memory handler for Finalburn Alpha ---------------------

#define SH2_BITS		(16)					// 16 = 0x10000 page size
#define SH2_PAGE_COUNT  (1 << (32 - SH2_BITS))	// Number of pages
#define SH2_SHIFT		(SH2_BITS)				// Shift value = page bits
#define SH2_PAGE_SIZE	(1 << SH2_BITS)			// Page size
#define SH2_PAGEM		(SH2_PAGE_SIZE - 1)
#define SH2_WADD		(SH2_PAGE_COUNT)		// Value to add for write section = Number of pages
#define SH2_MASK		(SH2_WADD - 1)

#define	SH2_MAXHANDLER	(8)


#define SH2_IDLE_SLOTS	(16)
#define SH2_IDLE_SLOT(pc) (((pc) >> 1) & (SH2_IDLE_SLOTS - 1))

typedef struct
{
	UINT32 pc, gen, touched, total;
	INT32 icount;
	UINT32 regs[22];
} SH2IDLE;

typedef struct 
{
	SH2	sh2;
	unsigned char * MemMap[SH2_PAGE_COUNT * 3];
	pSh2ReadByteHandler ReadByte[SH2_MAXHANDLER];
	pSh2WriteByteHandler WriteByte[SH2_MAXHANDLER];
	pSh2ReadWordHandler ReadWord[SH2_MAXHANDLER];
	pSh2WriteWordHandler WriteWord[SH2_MAXHANDLER];
	pSh2ReadLongHandler ReadLong[SH2_MAXHANDLER];
	pSh2WriteLongHandler WriteLong[SH2_MAXHANDLER];
	
	unsigned char * opbase;
	int suspend;

	// external dma requests (DREQ0/1)
	int dreq[2];
	int dreq_pulse[2];
	UINT32 wdt_csr, wdt_cnt, wdt_base, wdt_next;
	UINT32 wdt_ovf_unread;	// OVF set since WTCSR was last read: writing 0 doesn't clear it
	UINT32 frt_unread;		// FTCSR flags set since FTCSR was last read: writing 0 doesn't clear them (bit 0: read, not written yet)

	// serial interface status / receive data (only with Sh2SetSciLink())
	UINT8 sci_ssr, sci_rdr;

	UINT16 last_op;			// last instruction run: an interrupt waits after some (sh2_irq_inhibit)

	// external interrupt vector (ICR.VECMD = 1), autovector when NULL
	int (*irq_vector_cb)(int line);
	INT32 is_slave; // BCR1.MASTER, the MD5 pin

	// idle loop detection, see sh2_idle_check()
	SH2IDLE idle[SH2_IDLE_SLOTS];
	INT32 idle_wait[SH2_IDLE_SLOTS];
	UINT32 idle_gen;

	// per instruction checks are needed (see sh2_update_events())
	INT32 slow;
	INT32 event_icount;
} SH2EXT;

static SH2EXT * pSh2Ext;
static INT32 sh2_in_exception = 0; // inside an external vector callback
static SH2EXT * Sh2Ext = NULL;
static int nSh2Count = 0;
static int sci_link = 0; // the serial interfaces of cpu 0 and 1 are wired together (32x)

static INT32 core_idle(INT32 cycles)
{
	Sh2Idle(cycles);

	return cycles;
}

static void core_set_irq(INT32 /*cpu*/, INT32 line, INT32 state)
{
	Sh2SetIRQLine(line, state);
}

cpu_core_config Sh2Config =
{
	"SH-2",
	Sh2Open,
	Sh2Close,
	Sh2CheatReadByte,
	Sh2CheatWriteByte,
	Sh2GetActive,
	Sh2TotalCycles,
	Sh2NewFrame,
	core_idle,
	core_set_irq,
	Sh2Run,
	Sh2StopRun,
	Sh2Reset,
	Sh2Scan,
	Sh2Exit,
	0xffffffff,
	1 // big endian
};

/* SH-2 Memory Map:
 * 0x00000000 ~ 0x07ffffff : user
 * 0x08000000 ~ 0x0fffffff : user ( mirror )
 * 0x10000000 ~ 0x17ffffff : user ( mirror )
 * 0x18000000 ~ 0x1fffffff : user ( mirror )
 * 0x20000000 ~ 0x27ffffff : user ( mirror )
 * 0x28000000 ~ 0x2fffffff : user ( mirror )
 * 0x30000000 ~ 0x37ffffff : user ( mirror )
 * 0x38000000 ~ 0x3fffffff : user ( mirror )
 * 0x40000000 ~ 0xbfffffff : fill with 0xa5
 * 0xc0000000 ~ 0xdfffffff : extend user
 * 0xe0000000 ~ 0xffffffff : internal mem
 */
 
int Sh2MapMemory(unsigned char* pMemory, unsigned int nStart, unsigned int nEnd, int nType)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2MapMemory called without init\n"));
#endif

	unsigned char* Ptr = pMemory - nStart;
	unsigned char** pMemMap = pSh2Ext->MemMap + (nStart >> SH2_SHIFT);
	int need_mirror = (nStart < 0x08000000) ? 1 : 0;
		
	for (unsigned long long i = (nStart & ~SH2_PAGEM); i <= nEnd; i += SH2_PAGE_SIZE, pMemMap++) {
		if (nType & 0x01 /*SM_READ*/)  pMemMap[0] 			= Ptr + i;
		if (nType & 0x02 /*SM_WRITE*/) pMemMap[SH2_WADD] 	= Ptr + i;
		if (nType & 0x04 /*SM_FETCH*/) pMemMap[SH2_WADD*2]	= Ptr + i;
		
		if ( need_mirror ) {
			if (nType & 0x01 /*SM_READ*/)  {
				pMemMap[0 + (0x08000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[0 + (0x10000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[0 + (0x18000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[0 + (0x20000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[0 + (0x28000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[0 + (0x30000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[0 + (0x38000000 >> SH2_SHIFT)] = Ptr + i;
			}
			if (nType & 0x02 /*SM_WRITE*/) {
				pMemMap[SH2_WADD + (0x08000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD + (0x10000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD + (0x18000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD + (0x20000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD + (0x28000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD + (0x30000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD + (0x38000000 >> SH2_SHIFT)] = Ptr + i;
			}
			if (nType & 0x04 /*SM_FETCH*/) {
				pMemMap[SH2_WADD*2 + (0x08000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD*2 + (0x10000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD*2 + (0x18000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD*2 + (0x20000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD*2 + (0x28000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD*2 + (0x30000000 >> SH2_SHIFT)] = Ptr + i;
				pMemMap[SH2_WADD*2 + (0x38000000 >> SH2_SHIFT)] = Ptr + i;
			}
		}
	}
	return 0;
}

int Sh2MapHandler(uintptr_t nHandler, unsigned int nStart, unsigned int nEnd, int nType)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2MapHandler called without init\n"));
#endif

	unsigned char** pMemMap = pSh2Ext->MemMap + (nStart >> SH2_SHIFT);
	int need_mirror = (nStart < 0x08000000) ? 1 : 0;
	
	for (unsigned long long i = (nStart & ~SH2_PAGEM); i <= nEnd; i += SH2_PAGE_SIZE, pMemMap++) {
		if (nType & 0x01 /*SM_READ*/)  pMemMap[0]		 	= (unsigned char*)nHandler;
		if (nType & 0x02 /*SM_WRITE*/) pMemMap[SH2_WADD] 	= (unsigned char*)nHandler;
		if (nType & 0x04 /*SM_FETCH*/) pMemMap[SH2_WADD*2]	= (unsigned char*)nHandler;
		
		if ( need_mirror ) {
			if (nType & 0x01 /*SM_READ*/)  {
				pMemMap[0 + (0x08000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[0 + (0x10000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[0 + (0x18000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[0 + (0x20000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[0 + (0x28000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[0 + (0x30000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[0 + (0x38000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
			}
			if (nType & 0x02 /*SM_WRITE*/) {
				pMemMap[SH2_WADD + (0x08000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD + (0x10000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD + (0x18000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD + (0x20000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD + (0x28000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD + (0x30000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD + (0x38000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
			}
			if (nType & 0x04 /*SM_FETCH*/) {
				pMemMap[SH2_WADD*2 + (0x08000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD*2 + (0x10000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD*2 + (0x18000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD*2 + (0x20000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD*2 + (0x28000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD*2 + (0x30000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
				pMemMap[SH2_WADD*2 + (0x38000000 >> SH2_SHIFT)] = (unsigned char*)nHandler;
			}
		}
		
	}
	return 0;
}

int Sh2SetReadByteHandler(int i, pSh2ReadByteHandler pHandler)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetReadByteHandler called without init\n"));
	if (i >= SH2_MAXHANDLER) bprintf(PRINT_ERROR, _T("Sh2SetReadByteHandler called with invalid index %x\n"), i);
#endif

	if (i >= SH2_MAXHANDLER) return 1;
	pSh2Ext->ReadByte[i] = pHandler;
	return 0;
}

int Sh2SetWriteByteHandler(int i, pSh2WriteByteHandler pHandler)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetWriteByteHandler called without init\n"));
	if (i >= SH2_MAXHANDLER) bprintf(PRINT_ERROR, _T("Sh2SetWriteByteHandler called with invalid index %x\n"), i);
#endif

	if (i >= SH2_MAXHANDLER) return 1;
	pSh2Ext->WriteByte[i] = pHandler;
	return 0;
}

int Sh2SetReadWordHandler(int i, pSh2ReadWordHandler pHandler)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetReadWordHandler called without init\n"));
	if (i >= SH2_MAXHANDLER) bprintf(PRINT_ERROR, _T("Sh2SetReadWordHandler called with invalid index %x\n"), i);
#endif

	if (i >= SH2_MAXHANDLER) return 1;
	pSh2Ext->ReadWord[i] = pHandler;
	return 0;
}

int Sh2SetWriteWordHandler(int i, pSh2WriteWordHandler pHandler)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetWriteWordHandler called without init\n"));
	if (i >= SH2_MAXHANDLER) bprintf(PRINT_ERROR, _T("Sh2SetWriteWordHandler called with invalid index %x\n"), i);
#endif

	if (i >= SH2_MAXHANDLER) return 1;
	pSh2Ext->WriteWord[i] = pHandler;
	return 0;
}

int Sh2SetReadLongHandler(int i, pSh2ReadLongHandler pHandler)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetReadLongHandler called without init\n"));
	if (i >= SH2_MAXHANDLER) bprintf(PRINT_ERROR, _T("Sh2SetReadLongHandler called with invalid index %x\n"), i);
#endif

	if (i >= SH2_MAXHANDLER) return 1;
	pSh2Ext->ReadLong[i] = pHandler;
	return 0;
}

int Sh2SetWriteLongHandler(int i, pSh2WriteLongHandler pHandler)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetWriteLongHandler called without init\n"));
	if (i >= SH2_MAXHANDLER) bprintf(PRINT_ERROR, _T("Sh2SetWriteLongHandler called with invalid index %x\n"), i);
#endif

	if (i >= SH2_MAXHANDLER) return 1;
	pSh2Ext->WriteLong[i] = pHandler;
	return 0;
}

unsigned char  __fastcall Sh2InnerReadByte(unsigned int a) 
{ 
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2InnerReadByte called without init\n"));
#endif

	return sh2_internal_r((a & 0x1fc)>>2, ~(0xff << (((~a) & 3)*8))) >> (((~a) & 3)*8); 
}

unsigned short __fastcall Sh2InnerReadWord(unsigned int a) 
{ 
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2InnerReadWord called without init\n"));
#endif

	return sh2_internal_r((a & 0x1fc)>>2, ~(0xffff << (((~a) & 2)*8))) >> (((~a) & 2)*8); 
}

unsigned int   __fastcall Sh2InnerReadLong(unsigned int a) 
{ 
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2InnerReadLong called without init\n"));
#endif

	return sh2_internal_r((a & 0x1fc)>>2, 0); 
}

void __fastcall Sh2InnerWriteByte(unsigned int a, unsigned char d) 
{ 
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2InnerWriteByte called without init\n"));
#endif

	//bprintf(0, _T("Attempt to write byte value   %02x to location %8x   offset: %04x\n"), d, a, (a & 0x1fc)>>2);
	sh2_internal_w((a & 0x1fc)>>2, d << (((~a) & 3)*8), ~(0xff << (((~a) & 3)*8)));
}

void __fastcall Sh2InnerWriteWord(unsigned int a, unsigned short d) 
{ 
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2InnerWriteWord called without init\n"));
#endif

	sh2_internal_w((a & 0x1fc)>>2, d << (((~a) & 2)*8), ~(0xffff << (((~a) & 2)*8)));
}

void __fastcall Sh2InnerWriteLong(unsigned int a, unsigned int d) 
{ 
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2InnerWriteLong called without init\n"));
#endif

	sh2_internal_w((a & 0x1fc)>>2, d, 0);
}

unsigned char  __fastcall Sh2EmptyReadByte(unsigned int) { return 0xa5; }
unsigned short __fastcall Sh2EmptyReadWord(unsigned int) { return 0xa5a5; }
unsigned int   __fastcall Sh2EmptyReadLong(unsigned int) { return 0xa5a5a5a5; }
void __fastcall Sh2EmptyWriteByte(unsigned int, unsigned char) { }
void __fastcall Sh2EmptyWriteWord(unsigned int, unsigned short) { }
void __fastcall Sh2EmptyWriteLong(unsigned int, unsigned int) { }

void Sh2Exit()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2Exit called without init\n"));
#endif

	has_sh2 = 0;

	if (Sh2Ext) {
		free(Sh2Ext);
		Sh2Ext = NULL;
	}
	pSh2Ext = NULL;
	nSh2Count = 0;
	
	DebugCPU_SH2Initted = 0;

	return;
}

void Sh2CheatWriteByte(UINT32 a, UINT8 d)
{
	Sh2WriteByte(a,d);
}

UINT8 Sh2CheatReadByte(UINT32 a)
{
	return Sh2ReadByte(a);
}

static void sh2_build_optab();

int Sh2Init(int nCount)
{
	DebugCPU_SH2Initted = 1;

	has_sh2 = 1;

	Sh2Ext = (SH2EXT *)malloc(sizeof(SH2EXT) * nCount);
	if (Sh2Ext == NULL) {
		Sh2Exit();
		return 1;
	}
	memset(Sh2Ext, 0, sizeof(SH2EXT) * nCount);
	nSh2Count = nCount;
	sci_link = 0;

	sh2_build_optab();

	// init default memory handler
	for (int i=0; i<nCount; i++) {
		pSh2Ext = Sh2Ext + i;
		sh2 = & (pSh2Ext->sh2);

		sh2->sh2_eat_cycles = 1;

		Sh2MapHandler(SH2_MAXHANDLER - 1, 0xE0000000, 0xFFFFFFFF, 0x07);
		Sh2MapHandler(SH2_MAXHANDLER - 2, 0x40000000, 0xBFFFFFFF, 0x07);
//		Sh2MapHandler(SH2_MAXHANDLER - 3, 0xC0000000, 0xDFFFFFFF, 0x07);

		Sh2SetReadByteHandler (SH2_MAXHANDLER - 1, Sh2InnerReadByte);
		Sh2SetReadWordHandler (SH2_MAXHANDLER - 1, Sh2InnerReadWord);
		Sh2SetReadLongHandler (SH2_MAXHANDLER - 1, Sh2InnerReadLong);
		Sh2SetWriteByteHandler(SH2_MAXHANDLER - 1, Sh2InnerWriteByte);		
		Sh2SetWriteWordHandler(SH2_MAXHANDLER - 1, Sh2InnerWriteWord);
		Sh2SetWriteLongHandler(SH2_MAXHANDLER - 1, Sh2InnerWriteLong);
		
		Sh2SetReadByteHandler (SH2_MAXHANDLER - 2, Sh2EmptyReadByte);
		Sh2SetReadWordHandler (SH2_MAXHANDLER - 2, Sh2EmptyReadWord);
		Sh2SetReadLongHandler (SH2_MAXHANDLER - 2, Sh2EmptyReadLong);
		Sh2SetWriteByteHandler(SH2_MAXHANDLER - 2, Sh2EmptyWriteByte);		
		Sh2SetWriteWordHandler(SH2_MAXHANDLER - 2, Sh2EmptyWriteWord);
		Sh2SetWriteLongHandler(SH2_MAXHANDLER - 2, Sh2EmptyWriteLong);

		CpuCheatRegister(i, &Sh2Config);
	}

	return 0;
}

void Sh2Open(const int i)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2Open called without init\n"));
#endif

	pSh2Ext = Sh2Ext + i;
	sh2 = & (pSh2Ext->sh2);

#if FAST_OP_FETCH
	// readop_pr is shared by all cpus, rebuild it for the selected one
	if (nSh2Count > 1) {
		UINT32 fpc = (sh2->delay ? sh2->delay : sh2->pc) & AM;
		readop_pr = pSh2Ext->MemMap[ (fpc >> SH2_SHIFT) + SH2_WADD * 2 ];
		pSh2Ext->opbase = readop_pr - (fpc & ~SH2_PAGEM);
	}
#endif
}

void Sh2Close()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2Close called without init\n"));
#endif
}

void Sh2SetEatCycles(int i)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetEatCycles called without init\n"));
#endif

	sh2->sh2_eat_cycles = i;
}

int Sh2GetActive()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2GetActive called without init\n"));
#endif

	return (pSh2Ext) ? (int)(pSh2Ext - Sh2Ext) : 0;
}

void Sh2Reset(unsigned int pc, unsigned r15)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2Reset called without init\n"));
#endif

	INT32 tmp_eat_cycles = sh2->sh2_eat_cycles;
	int (*tmp_irq_callback)(int irqline) = sh2->irq_callback;

	memset(sh2, 0, sizeof(SH2));

	sh2->sh2_eat_cycles = tmp_eat_cycles; // save & restore init-time variables
	sh2->irq_callback = tmp_irq_callback;

	sh2->pc = pc;
	sh2->r[15] = r15;
	sh2->sr = I;
	
	change_pc(sh2->pc & AM);

	sh2->internal_irq_level = -1;

	pSh2Ext->sci_ssr = 0x84; // TDRE, TEND
	pSh2Ext->sci_rdr = 0;
	pSh2Ext->last_op = 0;
}

//----------------------------------------------------------------

unsigned char program_read_byte_32be(unsigned int /*A*/)
{
	return 0;	
}

unsigned short program_read_word_32be(unsigned int /*A*/)
{
	return 0;
}

unsigned int program_read_dword_32be(unsigned int /*A*/)
{
	return 0;
}

void program_write_byte_32be(unsigned int /*A*/, unsigned char /*V*/)
{
}

void program_write_word_32be(unsigned int /*A*/, unsigned short /*V*/)
{
}

void program_write_dword_32be(unsigned int /*A*/, unsigned int /*V*/)
{
}

#if FAST_OP_FETCH

#ifdef LSB_FIRST
#define cpu_readop16(A) ((uintptr_t)readop_pr >= SH2_MAXHANDLER) ? *(unsigned short *)(pSh2Ext->opbase + ((A) ^ 0x02)) : pSh2Ext->ReadWord[(uintptr_t)readop_pr](A);
#else
#define cpu_readop16(A) ((uintptr_t)readop_pr >= SH2_MAXHANDLER) ? *(unsigned short *)(pSh2Ext->opbase + ((A))) : pSh2Ext->ReadWord[(uintptr_t)readop_pr](A);
#endif

#else

SH2_INLINE unsigned short cpu_readop16(unsigned int A)
{
	unsigned char * pr;
	pr = pSh2Ext->MemMap[ (A >> SH2_SHIFT) + SH2_WADD * 2 ];
	if ( (uintptr_t)pr >= SH2_MAXHANDLER ) {
#ifdef LSB_FIRST
		A ^= 2;
#endif
		return *((unsigned short *)(pr + (A & SH2_PAGEM)));
	}
	return pSh2Ext->ReadWord[pr](A);
}

#endif

// ------------------------------------------------------

static UINT32 sh2_mem_touched; // incremented by handler reads
static void sh2_idle_check(UINT32 last);

// after a short backward branch at ppc - 2 (delay slot included in the loop when slot is 1)
#define SH2_IDLE_CHECK(disp, slot) \
	if ((UINT32)((disp) + 32) < 32 && --pSh2Ext->idle_wait[SH2_IDLE_SLOT(sh2->ppc)] < 0) sh2_idle_check(sh2->ppc - 2 + (slot) * 2)

// backward branch not taken: the loop was left, its next iteration isn't the following one
#define SH2_IDLE_EXIT(d) \
	if ((INT8)(d) < 0) pSh2Ext->idle[SH2_IDLE_SLOT(sh2->ppc)].gen = pSh2Ext->idle_gen - 1

SH2_INLINE UINT8 RB(UINT32 A)
{
/*	if (A >= 0xe0000000) return sh2_internal_r((A & 0x1fc)>>2, ~(0xff << (((~A) & 3)*8))) >> (((~A) & 3)*8);
	if (A >= 0xc0000000) return program_read_byte_32be(A);
	if (A >= 0x40000000) return 0xa5;
	return program_read_byte_32be(A & AM); */
	
	unsigned char * pr;
	pr = pSh2Ext->MemMap[ A >> SH2_SHIFT ];
	if ( (uintptr_t)pr >= SH2_MAXHANDLER ) {
#ifdef LSB_FIRST
		A ^= 3;
#endif
		return pr[A & SH2_PAGEM];
	}
	sh2_mem_touched++;
	return pSh2Ext->ReadByte[(uintptr_t)pr](A);
}

SH2_INLINE UINT16 RW(UINT32 A)
{
/*	if (A >= 0xe0000000) return sh2_internal_r((A & 0x1fc)>>2, ~(0xffff << (((~A) & 2)*8))) >> (((~A) & 2)*8);
	if (A >= 0xc0000000) return program_read_word_32be(A);
	if (A >= 0x40000000) return 0xa5a5;
	return program_read_word_32be(A & AM); */
	
	unsigned char * pr;
	pr = pSh2Ext->MemMap[ A >> SH2_SHIFT ];
	if ( (uintptr_t)pr >= SH2_MAXHANDLER ) {
#ifdef LSB_FIRST
		A ^= 2;
#endif
		//return (pr[A & SH2_PAGEM] << 8) | pr[(A & SH2_PAGEM) + 1];
		return *((unsigned short *)(pr + (A & SH2_PAGEM)));
	}
	sh2_mem_touched++;
	return pSh2Ext->ReadWord[(uintptr_t)pr](A);
}

SH2_INLINE UINT16 OPRW(UINT32 A)
{

	unsigned char * pr;
	pr = pSh2Ext->MemMap[ (A >> SH2_SHIFT) + SH2_WADD * 2 ];
	if ( (uintptr_t)pr >= SH2_MAXHANDLER ) {
#ifdef LSB_FIRST
		A ^= 2;
#endif
		return *((unsigned short *)(pr + (A & SH2_PAGEM)));
	}
	
	return 0x0000;
}

SH2_INLINE UINT32 RL(UINT32 A)
{
/*	if (A >= 0xe0000000) return sh2_internal_r((A & 0x1fc)>>2, 0);
	if (A >= 0xc0000000) return program_read_dword_32be(A);
	if (A >= 0x40000000) return 0xa5a5a5a5;
	return program_read_dword_32be(A & AM);		*/
	
	unsigned char * pr;
	pr = pSh2Ext->MemMap[ A >> SH2_SHIFT ];
	if ( (uintptr_t)pr >= SH2_MAXHANDLER ) {
		//return (pr[(A & SH2_PAGEM) + 0] << 24) | (pr[(A & SH2_PAGEM) + 1] << 16) | (pr[(A & SH2_PAGEM) + 2] <<  8) | (pr[(A & SH2_PAGEM) + 3] <<  0);
		return *((unsigned int *)(pr + (A & SH2_PAGEM)));
	}
	sh2_mem_touched++;
	return pSh2Ext->ReadLong[(uintptr_t)pr](A);
}

SH2_INLINE void WB(UINT32 A, UINT8 V)
{
/*	if (A >= 0xe0000000) { sh2_internal_w((A & 0x1fc)>>2, V << (((~A) & 3)*8), ~(0xff << (((~A) & 3)*8))); return; }
	if (A >= 0xc0000000) { program_write_byte_32be(A,V); return; }
	if (A >= 0x40000000) return;
	program_write_byte_32be(A & AM,V); */
	
	unsigned char* pr;
	pr = pSh2Ext->MemMap[(A >> SH2_SHIFT) + SH2_WADD];
	if ((uintptr_t)pr >= SH2_MAXHANDLER) {
#ifdef LSB_FIRST
		A ^= 3;
#endif
		pr[A & SH2_PAGEM] = (unsigned char)V;
		return;
	}
	pSh2Ext->WriteByte[(uintptr_t)pr](A, V);
}

SH2_INLINE void WW(UINT32 A, UINT16 V)
{
/*	if (A >= 0xe0000000) { sh2_internal_w((A & 0x1fc)>>2, V << (((~A) & 2)*8), ~(0xffff << (((~A) & 2)*8))); return; }
	if (A >= 0xc0000000) { program_write_word_32be(A,V); return; }
	if (A >= 0x40000000) return;
	program_write_word_32be(A & AM,V); */

	unsigned char * pr;
	pr = pSh2Ext->MemMap[(A >> SH2_SHIFT) + SH2_WADD];
	if ((uintptr_t)pr >= SH2_MAXHANDLER) {
#ifdef LSB_FIRST
		A ^= 2;
#endif
		*((unsigned short *)(pr + (A & SH2_PAGEM))) = (unsigned short)V;
		return;
	}
	pSh2Ext->WriteWord[(uintptr_t)pr](A, V);
}

SH2_INLINE void WL(UINT32 A, UINT32 V)
{
/*	if (A >= 0xe0000000) { sh2_internal_w((A & 0x1fc)>>2, V, 0); return; }
	if (A >= 0xc0000000) { program_write_dword_32be(A,V); return; }
	if (A >= 0x40000000) return;
	program_write_dword_32be(A & AM,V); */
	unsigned char * pr;
	pr = pSh2Ext->MemMap[(A >> SH2_SHIFT) + SH2_WADD];
	if ((uintptr_t)pr >= SH2_MAXHANDLER) {
		*((unsigned int *)(pr + (A & SH2_PAGEM))) = (unsigned int)V;
		return;
	}
	pSh2Ext->WriteLong[(uintptr_t)pr](A, V);
}

SH2_INLINE void sh2_exception(/*const char *message,*/ int irqline)
{
	int vector;

	pSh2Ext->idle_gen++;

	if (irqline != 16)
	{
		if (irqline <= (signed int)((sh2->sr >> 4) & 15)) /* If the cpu forbids this interrupt */
			return;

		// if this is an sh2 internal irq, use its vector
		if (sh2->internal_irq_level == irqline)
		{
			vector = sh2->internal_irq_vector;
			//LOG(("SH-2 #%d exception #%d (internal vector: $%x) after [%s]\n", cpu_getactivecpu(), irqline, vector, message));
		}
		else
		{
			if((sh2->m[0x38] & 0x00010000) && pSh2Ext->irq_vector_cb)
			{
				// external vector (ICR.VECMD), the device may change its irq lines meanwhile
				sh2_in_exception = 1;
				vector = pSh2Ext->irq_vector_cb(irqline) & 0x7f;
				sh2_in_exception = 0;
			}
			else if(sh2->m[0x38] & 0x00010000)
			{
				//vector = sh2->irq_callback(irqline);
				//LOG(("SH-2 #%d exception #%d (external vector: $%x) after [%s]\n", cpu_getactivecpu(), irqline, vector, message));
				//bprintf(0, _T("SH-2 exception #%d (external vector: $%x)\n"), irqline, vector);
				vector = 64 + irqline/2;
				
			}
			else
			{
				//sh2->irq_callback(irqline);
				vector = 64 + irqline/2;
				//LOG(("SH-2 #%d exception #%d (autovector: $%x) after [%s]\n", cpu_getactivecpu(), irqline, vector, message));
			}
		}
	}
	else
	{
		vector = 11;
		//LOG(("SH-2 #%d nmi exception (autovector: $%x) after [%s]\n", cpu_getactivecpu(), vector, message));
	}

	if (sh2->irq_line_hold[irqline]) {
		Sh2SetIRQLine_Internal(irqline, CPU_IRQSTATUS_NONE);
		sh2->irq_line_hold[irqline] = 0;
	}

	sh2->r[15] -= 4;
	WL( sh2->r[15], sh2->sr );		/* push SR onto stack */
	sh2->r[15] -= 4;
	WL( sh2->r[15], sh2->pc );		/* push PC onto stack */

	/* set I flags in SR */
	if (irqline > SH2_INT_15)
		sh2->sr = sh2->sr | I;
	else
		sh2->sr = (sh2->sr & ~I) | (irqline << 4);

	/* fetch PC */
	sh2->pc = RL( sh2->vbr + vector * 4 );
	change_pc(sh2->pc & AM);
}

#define CHECK_PENDING_IRQ(/*message*/)			\
do {											\
	int irq = -1;								\
	if (sh2->pending_irq & (1 <<  0)) irq =	0;	\
	if (sh2->pending_irq & (1 <<  1)) irq =	1;	\
	if (sh2->pending_irq & (1 <<  2)) irq =	2;	\
	if (sh2->pending_irq & (1 <<  3)) irq =	3;	\
	if (sh2->pending_irq & (1 <<  4)) irq =	4;	\
	if (sh2->pending_irq & (1 <<  5)) irq =	5;	\
	if (sh2->pending_irq & (1 <<  6)) irq =	6;	\
	if (sh2->pending_irq & (1 <<  7)) irq =	7;	\
	if (sh2->pending_irq & (1 <<  8)) irq =	8;	\
	if (sh2->pending_irq & (1 <<  9)) irq =	9;	\
	if (sh2->pending_irq & (1 << 10)) irq = 10;	\
	if (sh2->pending_irq & (1 << 11)) irq = 11;	\
	if (sh2->pending_irq & (1 << 12)) irq = 12;	\
	if (sh2->pending_irq & (1 << 13)) irq = 13;	\
	if (sh2->pending_irq & (1 << 14)) irq = 14;	\
	if (sh2->pending_irq & (1 << 15)) irq = 15;	\
	if ((sh2->internal_irq_level != -1) && (sh2->internal_irq_level > irq)) irq = sh2->internal_irq_level; \
	if (sh2->pending_irq & (1 << 16)) irq = 16;	\
	if (irq >= 0)								\
		sh2_exception(/*message,*/irq); 			\
} while(0)


#if USE_JUMPTABLE

	#include "sh2op.c"
	
#else

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1100  1       -
 *  ADD     Rm,Rn
 */
SH2_INLINE void ADD(UINT32 m, UINT32 n)
{
	sh2->r[n] += sh2->r[m];
}

/*  code                 cycles  t-bit
 *  0111 nnnn iiii iiii  1       -
 *  ADD     #imm,Rn
 */
SH2_INLINE void ADDI(UINT32 i, UINT32 n)
{
	sh2->r[n] += (INT32)(INT16)(INT8)i;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1110  1       carry
 *  ADDC    Rm,Rn
 */
SH2_INLINE void ADDC(UINT32 m, UINT32 n)
{
	UINT32 tmp0, tmp1;

	tmp1 = sh2->r[n] + sh2->r[m];
	tmp0 = sh2->r[n];
	sh2->r[n] = tmp1 + (sh2->sr & T);
	if (tmp0 > tmp1)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
	if (tmp1 > sh2->r[n])
		sh2->sr |= T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 1111  1       overflow
 *  ADDV    Rm,Rn
 */
SH2_INLINE void ADDV(UINT32 m, UINT32 n)
{
	INT32 dest, src, ans;

	if ((INT32) sh2->r[n] >= 0)
		dest = 0;
	else
		dest = 1;
	if ((INT32) sh2->r[m] >= 0)
		src = 0;
	else
		src = 1;
	src += dest;
	sh2->r[n] += sh2->r[m];
	if ((INT32) sh2->r[n] >= 0)
		ans = 0;
	else
		ans = 1;
	ans += dest;
	if (src == 0 || src == 2)
	{
		if (ans == 1)
			sh2->sr |= T;
		else
			sh2->sr &= ~T;
	}
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 1001  1       -
 *  AND     Rm,Rn
 */
SH2_INLINE void AND(UINT32 m, UINT32 n)
{
	sh2->r[n] &= sh2->r[m];
}


/*  code                 cycles  t-bit
 *  1100 1001 iiii iiii  1       -
 *  AND     #imm,R0
 */
SH2_INLINE void ANDI(UINT32 i)
{
	sh2->r[0] &= i;
}

/*  code                 cycles  t-bit
 *  1100 1101 iiii iiii  1       -
 *  AND.B   #imm,@(R0,GBR)
 */
SH2_INLINE void ANDM(UINT32 i)
{
	UINT32 temp;

	sh2->ea = sh2->gbr + sh2->r[0];
	temp = i & RB( sh2->ea );
	WB( sh2->ea, temp );
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}

/*  code                 cycles  t-bit
 *  1000 1011 dddd dddd  3/1     -
 *  BF      disp8
 */
SH2_INLINE void BF(UINT32 d)
{
	if ((sh2->sr & T) == 0)
	{
		INT32 disp = ((INT32)d << 24) >> 24;
		sh2->pc = sh2->ea = sh2->pc + disp * 2 + 2;
		change_pc(sh2->pc & AM);
		sh2->sh2_icount -= 2;
		sh2->sh2_total_cycles += 2;
		SH2_IDLE_CHECK(disp, 0);
	}
	else
	{
		SH2_IDLE_EXIT(d);
	}
}

/*  code                 cycles  t-bit
 *  1000 1111 dddd dddd  3/1     -
 *  BFS     disp8
 */
SH2_INLINE void BFS(UINT32 d)
{
	if ((sh2->sr & T) == 0)
	{
		INT32 disp = ((INT32)d << 24) >> 24;
		sh2->delay = sh2->pc;
		sh2->pc = sh2->ea = sh2->pc + disp * 2 + 2;
		sh2->sh2_icount--;
		sh2->sh2_total_cycles += 1;
		SH2_IDLE_CHECK(disp, 1);
	}
	else
	{
		SH2_IDLE_EXIT(d);
	}
}

/*  code                 cycles  t-bit
 *  1010 dddd dddd dddd  2       -
 *  BRA     disp12
 */
SH2_INLINE void BRA(UINT32 d)
{
	INT32 disp = ((INT32)d << 20) >> 20;

#if BUSY_LOOP_HACKS
	if (disp == -2)
	{
		UINT32 next_opcode = RW(sh2->ppc & AM);
		/* BRA  $
         * NOP
         */
		if (next_opcode == 0x0009) {
			//bprintf(0, _T("SH2: BUSY_LOOP_HACKS: %d\n"), sh2->sh2_icount);
			sh2->sh2_icount -= 9;
			sh2->sh2_total_cycles += 9;
		}
	}
#endif
	sh2->delay = sh2->pc;
	sh2->pc = sh2->ea = sh2->pc + disp * 2 + 2;
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
	SH2_IDLE_CHECK(disp, 1);
}

/*  code                 cycles  t-bit
 *  0000 mmmm 0010 0011  2       -
 *  BRAF    Rm
 */
SH2_INLINE void BRAF(UINT32 m)
{
	sh2->delay = sh2->pc;
	sh2->pc += sh2->r[m] + 2;
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  code                 cycles  t-bit
 *  1011 dddd dddd dddd  2       -
 *  BSR     disp12
 */
SH2_INLINE void BSR(UINT32 d)
{
	INT32 disp = ((INT32)d << 20) >> 20;

	sh2->pr = sh2->pc + 2;
	sh2->delay = sh2->pc;
	sh2->pc = sh2->ea = sh2->pc + disp * 2 + 2;
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  code                 cycles  t-bit
 *  0000 mmmm 0000 0011  2       -
 *  BSRF    Rm
 */
SH2_INLINE void BSRF(UINT32 m)
{
	sh2->pr = sh2->pc + 2;
	sh2->delay = sh2->pc;
	sh2->pc += sh2->r[m] + 2;
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  code                 cycles  t-bit
 *  1000 1001 dddd dddd  3/1     -
 *  BT      disp8
 */
SH2_INLINE void BT(UINT32 d)
{
	if ((sh2->sr & T) != 0)
	{
		INT32 disp = ((INT32)d << 24) >> 24;
		sh2->pc = sh2->ea = sh2->pc + disp * 2 + 2;
		change_pc(sh2->pc & AM);
		sh2->sh2_icount -= 2;
		sh2->sh2_total_cycles += 2;
		SH2_IDLE_CHECK(disp, 0);
	}
	else
	{
		SH2_IDLE_EXIT(d);
	}
}

/*  code                 cycles  t-bit
 *  1000 1101 dddd dddd  2/1     -
 *  BTS     disp8
 */
SH2_INLINE void BTS(UINT32 d)
{
	if ((sh2->sr & T) != 0)
	{
		INT32 disp = ((INT32)d << 24) >> 24;
		sh2->delay = sh2->pc;
		sh2->pc = sh2->ea = sh2->pc + disp * 2 + 2;
		sh2->sh2_icount--;
		sh2->sh2_total_cycles += 1;
		SH2_IDLE_CHECK(disp, 1);
	}
	else
	{
		SH2_IDLE_EXIT(d);
	}
}

/*  code                 cycles  t-bit
 *  0000 0000 0010 1000  1       -
 *  CLRMAC
 */
SH2_INLINE void CLRMAC(void)
{
	sh2->mach = 0;
	sh2->macl = 0;
}

/*  code                 cycles  t-bit
 *  0000 0000 0000 1000  1       -
 *  CLRT
 */
SH2_INLINE void CLRT(void)
{
	sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0000  1       comparison result
 *  CMP_EQ  Rm,Rn
 */
SH2_INLINE void CMPEQ(UINT32 m, UINT32 n)
{
	if (sh2->r[n] == sh2->r[m])
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0011  1       comparison result
 *  CMP_GE  Rm,Rn
 */
SH2_INLINE void CMPGE(UINT32 m, UINT32 n)
{
	if ((INT32) sh2->r[n] >= (INT32) sh2->r[m])
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0111  1       comparison result
 *  CMP_GT  Rm,Rn
 */
SH2_INLINE void CMPGT(UINT32 m, UINT32 n)
{
	if ((INT32) sh2->r[n] > (INT32) sh2->r[m])
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0110  1       comparison result
 *  CMP_HI  Rm,Rn
 */
SH2_INLINE void CMPHI(UINT32 m, UINT32 n)
{
	if ((UINT32) sh2->r[n] > (UINT32) sh2->r[m])
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0010  1       comparison result
 *  CMP_HS  Rm,Rn
 */
SH2_INLINE void CMPHS(UINT32 m, UINT32 n)
{
	if ((UINT32) sh2->r[n] >= (UINT32) sh2->r[m])
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}


/*  code                 cycles  t-bit
 *  0100 nnnn 0001 0101  1       comparison result
 *  CMP_PL  Rn
 */
SH2_INLINE void CMPPL(UINT32 n)
{
	if ((INT32) sh2->r[n] > 0)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0100 nnnn 0001 0001  1       comparison result
 *  CMP_PZ  Rn
 */
SH2_INLINE void CMPPZ(UINT32 n)
{
	if ((INT32) sh2->r[n] >= 0)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 1100  1       comparison result
 * CMP_STR  Rm,Rn
 */
SH2_INLINE void CMPSTR(UINT32 m, UINT32 n)
 {
  UINT32 temp;
  INT32 HH, HL, LH, LL;
  temp = sh2->r[n] ^ sh2->r[m];
  HH = (temp >> 24) & 0xff;
  HL = (temp >> 16) & 0xff;
  LH = (temp >> 8) & 0xff;
  LL = temp & 0xff;
  if (HH && HL && LH && LL)
   sh2->sr &= ~T;
  else
   sh2->sr |= T;
 }


/*  code                 cycles  t-bit
 *  1000 1000 iiii iiii  1       comparison result
 *  CMP/EQ #imm,R0
 */
SH2_INLINE void CMPIM(UINT32 i)
{
	UINT32 imm = (UINT32)(INT32)(INT16)(INT8)i;

	if (sh2->r[0] == imm)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0010 nnnn mmmm 0111  1       calculation result
 *  DIV0S   Rm,Rn
 */
SH2_INLINE void DIV0S(UINT32 m, UINT32 n)
{
	if ((sh2->r[n] & 0x80000000) == 0)
		sh2->sr &= ~Q;
	else
		sh2->sr |= Q;
	if ((sh2->r[m] & 0x80000000) == 0)
		sh2->sr &= ~M;
	else
		sh2->sr |= M;
	if ((sh2->r[m] ^ sh2->r[n]) & 0x80000000)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  code                 cycles  t-bit
 *  0000 0000 0001 1001  1       0
 *  DIV0U
 */
SH2_INLINE void DIV0U(void)
{
	sh2->sr &= ~(M | Q | T);
}

/*  code                 cycles  t-bit
 *  0011 nnnn mmmm 0100  1       calculation result
 *  DIV1 Rm,Rn
 */
SH2_INLINE void DIV1(UINT32 m, UINT32 n)
{
	UINT32 tmp0;
	UINT32 old_q;

	old_q = sh2->sr & Q;
	if (0x80000000 & sh2->r[n])
		sh2->sr |= Q;
	else
		sh2->sr &= ~Q;

	sh2->r[n] = (sh2->r[n] << 1) | (sh2->sr & T);

	if (!old_q)
	{
		if (!(sh2->sr & M))
		{
			tmp0 = sh2->r[n];
			sh2->r[n] -= sh2->r[m];
			if(!(sh2->sr & Q))
				if(sh2->r[n] > tmp0)
					sh2->sr |= Q;
				else
					sh2->sr &= ~Q;
			else
				if(sh2->r[n] > tmp0)
					sh2->sr &= ~Q;
				else
					sh2->sr |= Q;
		}
		else
		{
			tmp0 = sh2->r[n];
			sh2->r[n] += sh2->r[m];
			if(!(sh2->sr & Q))
			{
				if(sh2->r[n] < tmp0)
					sh2->sr &= ~Q;
				else
					sh2->sr |= Q;
			}
			else
			{
				if(sh2->r[n] < tmp0)
					sh2->sr |= Q;
				else
					sh2->sr &= ~Q;
			}
		}
	}
	else
	{
		if (!(sh2->sr & M))
		{
			tmp0 = sh2->r[n];
			sh2->r[n] += sh2->r[m];
			if(!(sh2->sr & Q))
				if(sh2->r[n] < tmp0)
					sh2->sr |= Q;
				else
					sh2->sr &= ~Q;
			else
				if(sh2->r[n] < tmp0)
					sh2->sr &= ~Q;
				else
					sh2->sr |= Q;
		}
		else
		{
			tmp0 = sh2->r[n];
			sh2->r[n] -= sh2->r[m];
			if(!(sh2->sr & Q))
				if(sh2->r[n] > tmp0)
					sh2->sr &= ~Q;
				else
					sh2->sr |= Q;
			else
				if(sh2->r[n] > tmp0)
					sh2->sr |= Q;
				else
					sh2->sr &= ~Q;
		}
	}

	tmp0 = (sh2->sr & (Q | M));
	if((!tmp0) || (tmp0 == 0x300)) /* if Q == M set T else clear T */
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  DMULS.L Rm,Rn */
SH2_INLINE void DMULS(UINT32 m, UINT32 n)
{
	UINT32 RnL, RnH, RmL, RmH, Res0, Res1, Res2;
	UINT32 temp0, temp1, temp2, temp3;
	INT32 tempm, tempn, fnLmL;

	tempn = (INT32) sh2->r[n];
	tempm = (INT32) sh2->r[m];
	if (tempn < 0)
		tempn = 0 - tempn;
	if (tempm < 0)
		tempm = 0 - tempm;
	if ((INT32) (sh2->r[n] ^ sh2->r[m]) < 0)
		fnLmL = -1;
	else
		fnLmL = 0;
	temp1 = (UINT32) tempn;
	temp2 = (UINT32) tempm;
	RnL = temp1 & 0x0000ffff;
	RnH = (temp1 >> 16) & 0x0000ffff;
	RmL = temp2 & 0x0000ffff;
	RmH = (temp2 >> 16) & 0x0000ffff;
	temp0 = RmL * RnL;
	temp1 = RmH * RnL;
	temp2 = RmL * RnH;
	temp3 = RmH * RnH;
	Res2 = 0;
	Res1 = temp1 + temp2;
	if (Res1 < temp1)
		Res2 += 0x00010000;
	temp1 = (Res1 << 16) & 0xffff0000;
	Res0 = temp0 + temp1;
	if (Res0 < temp0)
		Res2++;
	Res2 = Res2 + ((Res1 >> 16) & 0x0000ffff) + temp3;
	if (fnLmL < 0)
	{
		Res2 = ~Res2;
		if (Res0 == 0)
			Res2++;
		else
			Res0 = (~Res0) + 1;
	}
	sh2->mach = Res2;
	sh2->macl = Res0;
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  DMULU.L Rm,Rn */
SH2_INLINE void DMULU(UINT32 m, UINT32 n)
{
	UINT32 RnL, RnH, RmL, RmH, Res0, Res1, Res2;
	UINT32 temp0, temp1, temp2, temp3;

	RnL = sh2->r[n] & 0x0000ffff;
	RnH = (sh2->r[n] >> 16) & 0x0000ffff;
	RmL = sh2->r[m] & 0x0000ffff;
	RmH = (sh2->r[m] >> 16) & 0x0000ffff;
	temp0 = RmL * RnL;
	temp1 = RmH * RnL;
	temp2 = RmL * RnH;
	temp3 = RmH * RnH;
	Res2 = 0;
	Res1 = temp1 + temp2;
	if (Res1 < temp1)
		Res2 += 0x00010000;
	temp1 = (Res1 << 16) & 0xffff0000;
	Res0 = temp0 + temp1;
	if (Res0 < temp0)
		Res2++;
	Res2 = Res2 + ((Res1 >> 16) & 0x0000ffff) + temp3;
	sh2->mach = Res2;
	sh2->macl = Res0;
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  DT      Rn */
SH2_INLINE void DT(UINT32 n)
{
	sh2->r[n]--;
	if (sh2->r[n] == 0)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
#if BUSY_LOOP_HACKS
	{
		UINT32 next_opcode = RW(sh2->ppc & AM);
		/* DT   Rn
		 * BF   $-2
		 */
		if (next_opcode == 0x8bfd)
		{
			//bprintf(0, _T("SH2: BUSY_LOOP_HACKS %d (%d)--; \n"), sh2->r[n], sh2->sh2_icount);
			while (sh2->r[n] > 1 && sh2->sh2_icount > 4)
			{
				sh2->r[n]--;
				sh2->sh2_icount -= 4;	/* cycles for DT (1) and BF taken (3) */
				sh2->sh2_total_cycles += 4;
			}
		}
	}
#endif
}

/*  EXTS.B  Rm,Rn */
SH2_INLINE void EXTSB(UINT32 m, UINT32 n)
{
	sh2->r[n] = ((INT32)sh2->r[m] << 24) >> 24;
}

/*  EXTS.W  Rm,Rn */
SH2_INLINE void EXTSW(UINT32 m, UINT32 n)
{
	sh2->r[n] = ((INT32)sh2->r[m] << 16) >> 16;
}

/*  EXTU.B  Rm,Rn */
SH2_INLINE void EXTUB(UINT32 m, UINT32 n)
{
	sh2->r[n] = sh2->r[m] & 0x000000ff;
}

/*  EXTU.W  Rm,Rn */
SH2_INLINE void EXTUW(UINT32 m, UINT32 n)
{
	sh2->r[n] = sh2->r[m] & 0x0000ffff;
}

/*  JMP     @Rm */
SH2_INLINE void JMP(UINT32 m)
{
	sh2->delay = sh2->pc;
	sh2->pc = sh2->ea = sh2->r[m];
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  JSR     @Rm */
SH2_INLINE void JSR(UINT32 m)
{
	sh2->delay = sh2->pc;
	sh2->pr = sh2->pc + 2;
	sh2->pc = sh2->ea = sh2->r[m];
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}


/*  LDC     Rm,SR */
SH2_INLINE void LDCSR(UINT32 m)
{
	sh2->sr = sh2->r[m] & FLAGS;
	sh2->test_irq = 1;
	pSh2Ext->slow = 1;
}

/*  LDC     Rm,GBR */
SH2_INLINE void LDCGBR(UINT32 m)
{
	sh2->gbr = sh2->r[m];
}

/*  LDC     Rm,VBR */
SH2_INLINE void LDCVBR(UINT32 m)
{
	sh2->vbr = sh2->r[m];
}

/*  LDC.L   @Rm+,SR */
SH2_INLINE void LDCMSR(UINT32 m)
{
	sh2->ea = sh2->r[m];
	sh2->sr = RL( sh2->ea ) & FLAGS;
	sh2->r[m] += 4;
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
	sh2->test_irq = 1;
	pSh2Ext->slow = 1;
}

/*  LDC.L   @Rm+,GBR */
SH2_INLINE void LDCMGBR(UINT32 m)
{
	sh2->ea = sh2->r[m];
	sh2->gbr = RL( sh2->ea );
	sh2->r[m] += 4;
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}

/*  LDC.L   @Rm+,VBR */
SH2_INLINE void LDCMVBR(UINT32 m)
{
	sh2->ea = sh2->r[m];
	sh2->vbr = RL( sh2->ea );
	sh2->r[m] += 4;
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}

/*  LDS     Rm,MACH */
SH2_INLINE void LDSMACH(UINT32 m)
{
	sh2->mach = sh2->r[m];
}

/*  LDS     Rm,MACL */
SH2_INLINE void LDSMACL(UINT32 m)
{
	sh2->macl = sh2->r[m];
}

/*  LDS     Rm,PR */
SH2_INLINE void LDSPR(UINT32 m)
{
	sh2->pr = sh2->r[m];
}

/*  LDS.L   @Rm+,MACH */
SH2_INLINE void LDSMMACH(UINT32 m)
{
	sh2->ea = sh2->r[m];
	sh2->mach = RL( sh2->ea );
	sh2->r[m] += 4;
}

/*  LDS.L   @Rm+,MACL */
SH2_INLINE void LDSMMACL(UINT32 m)
{
	sh2->ea = sh2->r[m];
	sh2->macl = RL( sh2->ea );
	sh2->r[m] += 4;
}

/*  LDS.L   @Rm+,PR */
SH2_INLINE void LDSMPR(UINT32 m)
{
	sh2->ea = sh2->r[m];
	sh2->pr = RL( sh2->ea );
	sh2->r[m] += 4;
}

/*  MAC.L   @Rm+,@Rn+ */
SH2_INLINE void MAC_L(UINT32 m, UINT32 n)
{
	UINT32 RnL, RnH, RmL, RmH, Res0, Res1, Res2;
	UINT32 temp0, temp1, temp2, temp3;
	INT32 tempm, tempn, fnLmL;

	tempn = (INT32) RL( sh2->r[n] );
	sh2->r[n] += 4;
	tempm = (INT32) RL( sh2->r[m] );
	sh2->r[m] += 4;
	if ((INT32) (tempn ^ tempm) < 0)
		fnLmL = -1;
	else
		fnLmL = 0;
	if (tempn < 0)
		tempn = 0 - tempn;
	if (tempm < 0)
		tempm = 0 - tempm;
	temp1 = (UINT32) tempn;
	temp2 = (UINT32) tempm;
	RnL = temp1 & 0x0000ffff;
	RnH = (temp1 >> 16) & 0x0000ffff;
	RmL = temp2 & 0x0000ffff;
	RmH = (temp2 >> 16) & 0x0000ffff;
	temp0 = RmL * RnL;
	temp1 = RmH * RnL;
	temp2 = RmL * RnH;
	temp3 = RmH * RnH;
	Res2 = 0;
	Res1 = temp1 + temp2;
	if (Res1 < temp1)
		Res2 += 0x00010000;
	temp1 = (Res1 << 16) & 0xffff0000;
	Res0 = temp0 + temp1;
	if (Res0 < temp0)
		Res2++;
	Res2 = Res2 + ((Res1 >> 16) & 0x0000ffff) + temp3;
	if (fnLmL < 0)
	{
		Res2 = ~Res2;
		if (Res0 == 0)
			Res2++;
		else
			Res0 = (~Res0) + 1;
	}
	if (sh2->sr & S)
	{
		Res0 = sh2->macl + Res0;
		if (sh2->macl > Res0)
			Res2++;
		Res2 += (sh2->mach & 0x0000ffff);
		if (((INT32) Res2 < 0) && (Res2 < 0xffff8000))
		{
			Res2 = 0x00008000;
			Res0 = 0x00000000;
		}
		else if (((INT32) Res2 > 0) && (Res2 > 0x00007fff))
		{
			Res2 = 0x00007fff;
			Res0 = 0xffffffff;
		}
		sh2->mach = Res2;
		sh2->macl = Res0;
	}
	else
	{
		Res0 = sh2->macl + Res0;
		if (sh2->macl > Res0)
			Res2++;
		Res2 += sh2->mach;
		sh2->mach = Res2;
		sh2->macl = Res0;
	}
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}

/*  MAC.W   @Rm+,@Rn+ */
SH2_INLINE void MAC_W(UINT32 m, UINT32 n)
{{
	INT32 tempm, tempn, dest, src, ans;
	UINT32 templ;

	tempn = (INT32) RW( sh2->r[n] );
	sh2->r[n] += 2;
	tempm = (INT32) RW( sh2->r[m] );
	sh2->r[m] += 2;
	templ = sh2->macl;
	tempm = ((INT32) (short) tempn * (INT32) (short) tempm);
	if ((INT32) sh2->macl >= 0)
		dest = 0;
	else
		dest = 1;
	if ((INT32) tempm >= 0)
	{
		src = 0;
		tempn = 0;
	}
	else
	{
		src = 1;
		tempn = 0xffffffff;
	}
	src += dest;
	sh2->macl += tempm;
	if ((INT32) sh2->macl >= 0)
		ans = 0;
	else
		ans = 1;
	ans += dest;
	if (sh2->sr & S)
	{
		if (ans == 1)
			{
				if (src == 0)
					sh2->macl = 0x7fffffff;
				if (src == 2)
					sh2->macl = 0x80000000;
			}
	}
	else
	{
		sh2->mach += tempn;
		if (templ > sh2->macl)
			sh2->mach += 1;
		}
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}}

/*  MOV     Rm,Rn */
SH2_INLINE void MOV(UINT32 m, UINT32 n)
{
	sh2->r[n] = sh2->r[m];
}

/*  MOV.B   Rm,@Rn */
SH2_INLINE void MOVBS(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[n];
	WB( sh2->ea, sh2->r[m] & 0x000000ff);
}

/*  MOV.W   Rm,@Rn */
SH2_INLINE void MOVWS(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[n];
	WW( sh2->ea, sh2->r[m] & 0x0000ffff);
}

/*  MOV.L   Rm,@Rn */
SH2_INLINE void MOVLS(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[n];
	WL( sh2->ea, sh2->r[m] );
}

/*  MOV.B   @Rm,Rn */
SH2_INLINE void MOVBL(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[m];
	sh2->r[n] = (UINT32)(INT32)(INT16)(INT8) RB( sh2->ea );
}

/*  MOV.W   @Rm,Rn */
SH2_INLINE void MOVWL(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[m];
	sh2->r[n] = (UINT32)(INT32)(INT16) RW( sh2->ea );
}

/*  MOV.L   @Rm,Rn */
SH2_INLINE void MOVLL(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[m];
	sh2->r[n] = RL( sh2->ea );
}

/*  MOV.B   Rm,@-Rn */
SH2_INLINE void MOVBM(UINT32 m, UINT32 n)
{
	/* SMG : bug fix, was reading sh2->r[n] */
	UINT32 data = sh2->r[m] & 0x000000ff;

	sh2->r[n] -= 1;
	WB( sh2->r[n], data );
}

/*  MOV.W   Rm,@-Rn */
SH2_INLINE void MOVWM(UINT32 m, UINT32 n)
{
	UINT32 data = sh2->r[m] & 0x0000ffff;

	sh2->r[n] -= 2;
	WW( sh2->r[n], data );
}

/*  MOV.L   Rm,@-Rn */
SH2_INLINE void MOVLM(UINT32 m, UINT32 n)
{
	UINT32 data = sh2->r[m];

	sh2->r[n] -= 4;
	WL( sh2->r[n], data );
}

/*  MOV.B   @Rm+,Rn */
SH2_INLINE void MOVBP(UINT32 m, UINT32 n)
{
	sh2->r[n] = (UINT32)(INT32)(INT16)(INT8) RB( sh2->r[m] );
	if (n != m)
		sh2->r[m] += 1;
}

/*  MOV.W   @Rm+,Rn */
SH2_INLINE void MOVWP(UINT32 m, UINT32 n)
{
	sh2->r[n] = (UINT32)(INT32)(INT16) RW( sh2->r[m] );
	if (n != m)
		sh2->r[m] += 2;
}

/*  MOV.L   @Rm+,Rn */
SH2_INLINE void MOVLP(UINT32 m, UINT32 n)
{
	sh2->r[n] = RL( sh2->r[m] );
	if (n != m)
		sh2->r[m] += 4;
}

/*  MOV.B   Rm,@(R0,Rn) */
SH2_INLINE void MOVBS0(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[n] + sh2->r[0];
	WB( sh2->ea, sh2->r[m] & 0x000000ff );
}

/*  MOV.W   Rm,@(R0,Rn) */
SH2_INLINE void MOVWS0(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[n] + sh2->r[0];
	WW( sh2->ea, sh2->r[m] & 0x0000ffff );
}

/*  MOV.L   Rm,@(R0,Rn) */
SH2_INLINE void MOVLS0(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[n] + sh2->r[0];
	WL( sh2->ea, sh2->r[m] );
}

/*  MOV.B   @(R0,Rm),Rn */
SH2_INLINE void MOVBL0(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[m] + sh2->r[0];
	sh2->r[n] = (UINT32)(INT32)(INT16)(INT8) RB( sh2->ea );
}

/*  MOV.W   @(R0,Rm),Rn */
SH2_INLINE void MOVWL0(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[m] + sh2->r[0];
	sh2->r[n] = (UINT32)(INT32)(INT16) RW( sh2->ea );
}

/*  MOV.L   @(R0,Rm),Rn */
SH2_INLINE void MOVLL0(UINT32 m, UINT32 n)
{
	sh2->ea = sh2->r[m] + sh2->r[0];
	sh2->r[n] = RL( sh2->ea );
}

/*  MOV     #imm,Rn */
SH2_INLINE void MOVI(UINT32 i, UINT32 n)
{
	sh2->r[n] = (UINT32)(INT32)(INT16)(INT8) i;
}

/*  MOV.W   @(disp8,PC),Rn */
SH2_INLINE void MOVWI(UINT32 d, UINT32 n)
{
	UINT32 disp = d & 0xff;
	sh2->ea = sh2->pc + disp * 2 + 2;
	sh2->r[n] = (UINT32)(INT32)(INT16) RW( sh2->ea );
}

/*  MOV.L   @(disp8,PC),Rn */
SH2_INLINE void MOVLI(UINT32 d, UINT32 n)
{
	UINT32 disp = d & 0xff;
	sh2->ea = ((sh2->pc + 2) & ~3) + disp * 4;
	sh2->r[n] = RL( sh2->ea );
}

/*  MOV.B   @(disp8,GBR),R0 */
SH2_INLINE void MOVBLG(UINT32 d)
{
	UINT32 disp = d & 0xff;
	sh2->ea = sh2->gbr + disp;
	sh2->r[0] = (UINT32)(INT32)(INT16)(INT8) RB( sh2->ea );
}

/*  MOV.W   @(disp8,GBR),R0 */
SH2_INLINE void MOVWLG(UINT32 d)
{
	UINT32 disp = d & 0xff;
	sh2->ea = sh2->gbr + disp * 2;
	sh2->r[0] = (INT32)(INT16) RW( sh2->ea );
}

/*  MOV.L   @(disp8,GBR),R0 */
SH2_INLINE void MOVLLG(UINT32 d)
{
	UINT32 disp = d & 0xff;
	sh2->ea = sh2->gbr + disp * 4;
	sh2->r[0] = RL( sh2->ea );
}

/*  MOV.B   R0,@(disp8,GBR) */
SH2_INLINE void MOVBSG(UINT32 d)
{
	UINT32 disp = d & 0xff;
	sh2->ea = sh2->gbr + disp;
	WB( sh2->ea, sh2->r[0] & 0x000000ff );
}

/*  MOV.W   R0,@(disp8,GBR) */
SH2_INLINE void MOVWSG(UINT32 d)
{
	UINT32 disp = d & 0xff;
	sh2->ea = sh2->gbr + disp * 2;
	WW( sh2->ea, sh2->r[0] & 0x0000ffff );
}

/*  MOV.L   R0,@(disp8,GBR) */
SH2_INLINE void MOVLSG(UINT32 d)
{
	UINT32 disp = d & 0xff;
	sh2->ea = sh2->gbr + disp * 4;
	WL( sh2->ea, sh2->r[0] );
}

/*  MOV.B   R0,@(disp4,Rn) */
SH2_INLINE void MOVBS4(UINT32 d, UINT32 n)
{
	UINT32 disp = d & 0x0f;
	sh2->ea = sh2->r[n] + disp;
	WB( sh2->ea, sh2->r[0] & 0x000000ff );
}

/*  MOV.W   R0,@(disp4,Rn) */
SH2_INLINE void MOVWS4(UINT32 d, UINT32 n)
{
	UINT32 disp = d & 0x0f;
	sh2->ea = sh2->r[n] + disp * 2;
	WW( sh2->ea, sh2->r[0] & 0x0000ffff );
}

/* MOV.L Rm,@(disp4,Rn) */
SH2_INLINE void MOVLS4(UINT32 m, UINT32 d, UINT32 n)
{
	UINT32 disp = d & 0x0f;
	sh2->ea = sh2->r[n] + disp * 4;
	WL( sh2->ea, sh2->r[m] );
}

/*  MOV.B   @(disp4,Rm),R0 */
SH2_INLINE void MOVBL4(UINT32 m, UINT32 d)
{
	UINT32 disp = d & 0x0f;
	sh2->ea = sh2->r[m] + disp;
	sh2->r[0] = (UINT32)(INT32)(INT16)(INT8) RB( sh2->ea );
}

/*  MOV.W   @(disp4,Rm),R0 */
SH2_INLINE void MOVWL4(UINT32 m, UINT32 d)
{
	UINT32 disp = d & 0x0f;
	sh2->ea = sh2->r[m] + disp * 2;
	sh2->r[0] = (UINT32)(INT32)(INT16) RW( sh2->ea );
}

/*  MOV.L   @(disp4,Rm),Rn */
SH2_INLINE void MOVLL4(UINT32 m, UINT32 d, UINT32 n)
{
	UINT32 disp = d & 0x0f;
	sh2->ea = sh2->r[m] + disp * 4;
	sh2->r[n] = RL( sh2->ea );
}

/*  MOVA    @(disp8,PC),R0 */
SH2_INLINE void MOVA(UINT32 d)
{
	UINT32 disp = d & 0xff;
	sh2->ea = ((sh2->pc + 2) & ~3) + disp * 4;
	sh2->r[0] = sh2->ea;
}

/*  MOVT    Rn */
SH2_INLINE void MOVT(UINT32 n)
{
	sh2->r[n] = sh2->sr & T;
}

/*  MUL.L   Rm,Rn */
SH2_INLINE void MULL(UINT32 m, UINT32 n)
{
	sh2->macl = sh2->r[n] * sh2->r[m];
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  MULS    Rm,Rn */
SH2_INLINE void MULS(UINT32 m, UINT32 n)
{
	sh2->macl = (INT16) sh2->r[n] * (INT16) sh2->r[m];
}

/*  MULU    Rm,Rn */
SH2_INLINE void MULU(UINT32 m, UINT32 n)
{
	sh2->macl = (UINT16) sh2->r[n] * (UINT16) sh2->r[m];
}

/*  NEG     Rm,Rn */
SH2_INLINE void NEG(UINT32 m, UINT32 n)
{
	sh2->r[n] = 0 - sh2->r[m];
}

/*  NEGC    Rm,Rn */
SH2_INLINE void NEGC(UINT32 m, UINT32 n)
{
	UINT32 temp;

	temp = sh2->r[m];
	sh2->r[n] = -temp - (sh2->sr & T);
	if (temp || (sh2->sr & T))
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  NOP */
SH2_INLINE void NOP(void)
{
}

/*  NOT     Rm,Rn */
SH2_INLINE void NOT(UINT32 m, UINT32 n)
{
	sh2->r[n] = ~sh2->r[m];
}

/*  OR      Rm,Rn */
SH2_INLINE void OR(UINT32 m, UINT32 n)
{
	sh2->r[n] |= sh2->r[m];
}

/*  OR      #imm,R0 */
SH2_INLINE void ORI(UINT32 i)
{
	sh2->r[0] |= i;
}

/*  OR.B    #imm,@(R0,GBR) */
SH2_INLINE void ORM(UINT32 i)
{
	UINT32 temp;

	sh2->ea = sh2->gbr + sh2->r[0];
	temp = RB( sh2->ea );
	temp |= i;
	WB( sh2->ea, temp );
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}

/*  ROTCL   Rn */
SH2_INLINE void ROTCL(UINT32 n)
{
	UINT32 temp;

	temp = (sh2->r[n] >> 31) & T;
	sh2->r[n] = (sh2->r[n] << 1) | (sh2->sr & T);
	sh2->sr = (sh2->sr & ~T) | temp;
}

/*  ROTCR   Rn */
SH2_INLINE void ROTCR(UINT32 n)
{
	UINT32 temp;
	temp = (sh2->sr & T) << 31;
	if (sh2->r[n] & T)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
	sh2->r[n] = (sh2->r[n] >> 1) | temp;
}

/*  ROTL    Rn */
SH2_INLINE void ROTL(UINT32 n)
{
	sh2->sr = (sh2->sr & ~T) | ((sh2->r[n] >> 31) & T);
	sh2->r[n] = (sh2->r[n] << 1) | (sh2->r[n] >> 31);
}

/*  ROTR    Rn */
SH2_INLINE void ROTR(UINT32 n)
{
	sh2->sr = (sh2->sr & ~T) | (sh2->r[n] & T);
	sh2->r[n] = (sh2->r[n] >> 1) | (sh2->r[n] << 31);
}

/*  RTE */
SH2_INLINE void RTE(void)
{
	sh2->ea = sh2->r[15];
	sh2->delay = sh2->pc;
	sh2->pc = RL( sh2->ea );
	sh2->r[15] += 4;
	sh2->ea = sh2->r[15];
	sh2->sr = RL( sh2->ea ) & FLAGS;
	sh2->r[15] += 4;
	sh2->sh2_icount -= 3;
	sh2->sh2_total_cycles += 3;
	sh2->test_irq = 1;
	pSh2Ext->slow = 1;
}

/*  RTS */
SH2_INLINE void RTS(void)
{
	sh2->delay = sh2->pc;
	sh2->pc = sh2->ea = sh2->pr;
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  SETT */
SH2_INLINE void SETT(void)
{
	sh2->sr |= T;
}

/*  SHAL    Rn      (same as SHLL) */
SH2_INLINE void SHAL(UINT32 n)
{
	sh2->sr = (sh2->sr & ~T) | ((sh2->r[n] >> 31) & T);
	sh2->r[n] <<= 1;
}

/*  SHAR    Rn */
SH2_INLINE void SHAR(UINT32 n)
{
	sh2->sr = (sh2->sr & ~T) | (sh2->r[n] & T);
	sh2->r[n] = (UINT32)((INT32)sh2->r[n] >> 1);
}

/*  SHLL    Rn      (same as SHAL) */
SH2_INLINE void SHLL(UINT32 n)
{
	sh2->sr = (sh2->sr & ~T) | ((sh2->r[n] >> 31) & T);
	sh2->r[n] <<= 1;
}

/*  SHLL2   Rn */
SH2_INLINE void SHLL2(UINT32 n)
{
	sh2->r[n] <<= 2;
}

/*  SHLL8   Rn */
SH2_INLINE void SHLL8(UINT32 n)
{
	sh2->r[n] <<= 8;
}

/*  SHLL16  Rn */
SH2_INLINE void SHLL16(UINT32 n)
{
	sh2->r[n] <<= 16;
}

/*  SHLR    Rn */
SH2_INLINE void SHLR(UINT32 n)
{
	sh2->sr = (sh2->sr & ~T) | (sh2->r[n] & T);
	sh2->r[n] >>= 1;
}

/*  SHLR2   Rn */
SH2_INLINE void SHLR2(UINT32 n)
{
	sh2->r[n] >>= 2;
}

/*  SHLR8   Rn */
SH2_INLINE void SHLR8(UINT32 n)
{
	sh2->r[n] >>= 8;
}

/*  SHLR16  Rn */
SH2_INLINE void SHLR16(UINT32 n)
{
	sh2->r[n] >>= 16;
}

/*  SLEEP */
static void sh2_standby();

SH2_INLINE void SLEEP(void)
{
	if (sh2->m[0x24] & 0x800000) sh2_standby(); // SBYCR.SBY
	sh2->pc -= 2;
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
	/* Wait_for_exception; */
}

/*  STC     SR,Rn */
SH2_INLINE void STCSR(UINT32 n)
{
	sh2->r[n] = sh2->sr;
}

/*  STC     GBR,Rn */
SH2_INLINE void STCGBR(UINT32 n)
{
	sh2->r[n] = sh2->gbr;
}

/*  STC     VBR,Rn */
SH2_INLINE void STCVBR(UINT32 n)
{
	sh2->r[n] = sh2->vbr;
}

/*  STC.L   SR,@-Rn */
SH2_INLINE void STCMSR(UINT32 n)
{
	sh2->r[n] -= 4;
	sh2->ea = sh2->r[n];
	WL( sh2->ea, sh2->sr );
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  STC.L   GBR,@-Rn */
SH2_INLINE void STCMGBR(UINT32 n)
{
	sh2->r[n] -= 4;
	sh2->ea = sh2->r[n];
	WL( sh2->ea, sh2->gbr );
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  STC.L   VBR,@-Rn */
SH2_INLINE void STCMVBR(UINT32 n)
{
	sh2->r[n] -= 4;
	sh2->ea = sh2->r[n];
	WL( sh2->ea, sh2->vbr );
	sh2->sh2_icount--;
	sh2->sh2_total_cycles += 1;
}

/*  STS     MACH,Rn */
SH2_INLINE void STSMACH(UINT32 n)
{
	sh2->r[n] = sh2->mach;
}

/*  STS     MACL,Rn */
SH2_INLINE void STSMACL(UINT32 n)
{
	sh2->r[n] = sh2->macl;
}

/*  STS     PR,Rn */
SH2_INLINE void STSPR(UINT32 n)
{
	sh2->r[n] = sh2->pr;
}

/*  STS.L   MACH,@-Rn */
SH2_INLINE void STSMMACH(UINT32 n)
{
	sh2->r[n] -= 4;
	sh2->ea = sh2->r[n];
	WL( sh2->ea, sh2->mach );
}

/*  STS.L   MACL,@-Rn */
SH2_INLINE void STSMMACL(UINT32 n)
{
	sh2->r[n] -= 4;
	sh2->ea = sh2->r[n];
	WL( sh2->ea, sh2->macl );
}

/*  STS.L   PR,@-Rn */
SH2_INLINE void STSMPR(UINT32 n)
{
	sh2->r[n] -= 4;
	sh2->ea = sh2->r[n];
	WL( sh2->ea, sh2->pr );
}

/*  SUB     Rm,Rn */
SH2_INLINE void SUB(UINT32 m, UINT32 n)
{
	sh2->r[n] -= sh2->r[m];
}

/*  SUBC    Rm,Rn */
SH2_INLINE void SUBC(UINT32 m, UINT32 n)
{
	UINT32 tmp0, tmp1;

	tmp1 = sh2->r[n] - sh2->r[m];
	tmp0 = sh2->r[n];
	sh2->r[n] = tmp1 - (sh2->sr & T);
	if (tmp0 < tmp1)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
	if (tmp1 < sh2->r[n])
		sh2->sr |= T;
}

/*  SUBV    Rm,Rn */
SH2_INLINE void SUBV(UINT32 m, UINT32 n)
{
	INT32 dest, src, ans;

	if ((INT32) sh2->r[n] >= 0)
		dest = 0;
	else
		dest = 1;
	if ((INT32) sh2->r[m] >= 0)
		src = 0;
	else
		src = 1;
	src += dest;
	sh2->r[n] -= sh2->r[m];
	if ((INT32) sh2->r[n] >= 0)
		ans = 0;
	else
		ans = 1;
	ans += dest;
	if (src == 1)
	{
		if (ans == 1)
			sh2->sr |= T;
		else
			sh2->sr &= ~T;
	}
	else
		sh2->sr &= ~T;
}

/*  SWAP.B  Rm,Rn */
SH2_INLINE void SWAPB(UINT32 m, UINT32 n)
{
	UINT32 temp0, temp1;

	temp0 = sh2->r[m] & 0xffff0000;
	temp1 = (sh2->r[m] & 0x000000ff) << 8;
	sh2->r[n] = (sh2->r[m] >> 8) & 0x000000ff;
	sh2->r[n] = sh2->r[n] | temp1 | temp0;
}

/*  SWAP.W  Rm,Rn */
SH2_INLINE void SWAPW(UINT32 m, UINT32 n)
{
	UINT32 temp;

	temp = (sh2->r[m] >> 16) & 0x0000ffff;
	sh2->r[n] = (sh2->r[m] << 16) | temp;
}

/*  TAS.B   @Rn */
SH2_INLINE void TAS(UINT32 n)
{
	UINT32 temp;
	sh2->ea = sh2->r[n];
	/* Bus Lock enable */
	temp = RB( sh2->ea );
	if (temp == 0)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
	temp |= 0x80;
	/* Bus Lock disable */
	WB( sh2->ea, temp );
	sh2->sh2_icount -= 3;
	sh2->sh2_total_cycles += 3;
}

/*  TRAPA   #imm */
SH2_INLINE void TRAPA(UINT32 i)
{
	UINT32 imm = i & 0xff;

	sh2->ea = sh2->vbr + imm * 4;

	sh2->r[15] -= 4;
	WL( sh2->r[15], sh2->sr );
	sh2->r[15] -= 4;
	WL( sh2->r[15], sh2->pc );

	sh2->pc = RL( sh2->ea );
	change_pc(sh2->pc & AM);

	sh2->sh2_icount -= 7;
	sh2->sh2_total_cycles += 7;
}

/*  TST     Rm,Rn */
SH2_INLINE void TST(UINT32 m, UINT32 n)
{
	if ((sh2->r[n] & sh2->r[m]) == 0)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  TST     #imm,R0 */
SH2_INLINE void TSTI(UINT32 i)
{
	UINT32 imm = i & 0xff;

	if ((imm & sh2->r[0]) == 0)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
}

/*  TST.B   #imm,@(R0,GBR) */
SH2_INLINE void TSTM(UINT32 i)
{
	UINT32 imm = i & 0xff;

	sh2->ea = sh2->gbr + sh2->r[0];
	if ((imm & RB( sh2->ea )) == 0)
		sh2->sr |= T;
	else
		sh2->sr &= ~T;
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}

/*  XOR     Rm,Rn */
SH2_INLINE void XOR(UINT32 m, UINT32 n)
{
	sh2->r[n] ^= sh2->r[m];
}

/*  XOR     #imm,R0 */
SH2_INLINE void XORI(UINT32 i)
{
	UINT32 imm = i & 0xff;
	sh2->r[0] ^= imm;
}

/*  XOR.B   #imm,@(R0,GBR) */
SH2_INLINE void XORM(UINT32 i)
{
	UINT32 imm = i & 0xff;
	UINT32 temp;

	sh2->ea = sh2->gbr + sh2->r[0];
	temp = RB( sh2->ea );
	temp ^= imm;
	WB( sh2->ea, temp );
	sh2->sh2_icount -= 2;
	sh2->sh2_total_cycles += 2;
}

/*  XTRCT   Rm,Rn */
SH2_INLINE void XTRCT(UINT32 m, UINT32 n)
{
	UINT32 temp;

	temp = (sh2->r[m] << 16) & 0xffff0000;
	sh2->r[n] = (sh2->r[n] >> 16) & 0x0000ffff;
	sh2->r[n] |= temp;
}

/*****************************************************************************
 *  OPCODE DISPATCHERS
 *****************************************************************************/

enum {
	SH2OP_NOP,
	SH2OP_STCSR,
	SH2OP_BSRF,
	SH2OP_MOVBS0,
	SH2OP_MOVWS0,
	SH2OP_MOVLS0,
	SH2OP_MULL,
	SH2OP_CLRT,
	SH2OP_STSMACH,
	SH2OP_RTS,
	SH2OP_MOVBL0,
	SH2OP_MOVWL0,
	SH2OP_MOVLL0,
	SH2OP_MAC_L,
	SH2OP_STCGBR,
	SH2OP_SETT,
	SH2OP_DIV0U,
	SH2OP_STSMACL,
	SH2OP_SLEEP,
	SH2OP_STCVBR,
	SH2OP_BRAF,
	SH2OP_CLRMAC,
	SH2OP_MOVT,
	SH2OP_STSPR,
	SH2OP_RTE,
	SH2OP_MOVLS4,
	SH2OP_MOVBS,
	SH2OP_MOVWS,
	SH2OP_MOVLS,
	SH2OP_MOVBM,
	SH2OP_MOVWM,
	SH2OP_MOVLM,
	SH2OP_DIV0S,
	SH2OP_TST,
	SH2OP_AND,
	SH2OP_XOR,
	SH2OP_OR,
	SH2OP_CMPSTR,
	SH2OP_XTRCT,
	SH2OP_MULU,
	SH2OP_MULS,
	SH2OP_CMPEQ,
	SH2OP_CMPHS,
	SH2OP_CMPGE,
	SH2OP_DIV1,
	SH2OP_DMULU,
	SH2OP_CMPHI,
	SH2OP_CMPGT,
	SH2OP_SUB,
	SH2OP_SUBC,
	SH2OP_SUBV,
	SH2OP_ADD,
	SH2OP_DMULS,
	SH2OP_ADDC,
	SH2OP_ADDV,
	SH2OP_SHLL,
	SH2OP_SHLR,
	SH2OP_STSMMACH,
	SH2OP_STCMSR,
	SH2OP_ROTL,
	SH2OP_ROTR,
	SH2OP_LDSMMACH,
	SH2OP_LDCMSR,
	SH2OP_SHLL2,
	SH2OP_SHLR2,
	SH2OP_LDSMACH,
	SH2OP_JSR,
	SH2OP_LDCSR,
	SH2OP_MAC_W,
	SH2OP_DT,
	SH2OP_CMPPZ,
	SH2OP_STSMMACL,
	SH2OP_STCMGBR,
	SH2OP_CMPPL,
	SH2OP_LDSMMACL,
	SH2OP_LDCMGBR,
	SH2OP_SHLL8,
	SH2OP_SHLR8,
	SH2OP_LDSMACL,
	SH2OP_TAS,
	SH2OP_LDCGBR,
	SH2OP_SHAL,
	SH2OP_SHAR,
	SH2OP_STSMPR,
	SH2OP_STCMVBR,
	SH2OP_ROTCL,
	SH2OP_ROTCR,
	SH2OP_LDSMPR,
	SH2OP_LDCMVBR,
	SH2OP_SHLL16,
	SH2OP_SHLR16,
	SH2OP_LDSPR,
	SH2OP_JMP,
	SH2OP_LDCVBR,
	SH2OP_MOVLL4,
	SH2OP_MOVBL,
	SH2OP_MOVWL,
	SH2OP_MOVLL,
	SH2OP_MOV,
	SH2OP_MOVBP,
	SH2OP_MOVWP,
	SH2OP_MOVLP,
	SH2OP_NOT,
	SH2OP_SWAPB,
	SH2OP_SWAPW,
	SH2OP_NEGC,
	SH2OP_NEG,
	SH2OP_EXTUB,
	SH2OP_EXTUW,
	SH2OP_EXTSB,
	SH2OP_EXTSW,
	SH2OP_ADDI,
	SH2OP_MOVBS4,
	SH2OP_MOVWS4,
	SH2OP_MOVBL4,
	SH2OP_MOVWL4,
	SH2OP_CMPIM,
	SH2OP_BT,
	SH2OP_BF,
	SH2OP_BTS,
	SH2OP_BFS,
	SH2OP_MOVWI,
	SH2OP_BRA,
	SH2OP_BSR,
	SH2OP_MOVBSG,
	SH2OP_MOVWSG,
	SH2OP_MOVLSG,
	SH2OP_TRAPA,
	SH2OP_MOVBLG,
	SH2OP_MOVWLG,
	SH2OP_MOVLLG,
	SH2OP_MOVA,
	SH2OP_TSTI,
	SH2OP_ANDI,
	SH2OP_XORI,
	SH2OP_ORI,
	SH2OP_TSTM,
	SH2OP_ANDM,
	SH2OP_XORM,
	SH2OP_ORM,
	SH2OP_MOVLI,
	SH2OP_MOVI,
	SH2OP_COUNT
};

static UINT8 sh2_opid0000(UINT16 opcode)
{
	switch (opcode & 0x3F)
	{
	case 0x00: return SH2OP_NOP;
	case 0x01: return SH2OP_NOP;
	case 0x02: return SH2OP_STCSR;
	case 0x03: return SH2OP_BSRF;
	case 0x04: return SH2OP_MOVBS0;
	case 0x05: return SH2OP_MOVWS0;
	case 0x06: return SH2OP_MOVLS0;
	case 0x07: return SH2OP_MULL;
	case 0x08: return SH2OP_CLRT;
	case 0x09: return SH2OP_NOP;
	case 0x0a: return SH2OP_STSMACH;
	case 0x0b: return SH2OP_RTS;
	case 0x0c: return SH2OP_MOVBL0;
	case 0x0d: return SH2OP_MOVWL0;
	case 0x0e: return SH2OP_MOVLL0;
	case 0x0f: return SH2OP_MAC_L;

	case 0x10: return SH2OP_NOP;
	case 0x11: return SH2OP_NOP;
	case 0x12: return SH2OP_STCGBR;
	case 0x13: return SH2OP_NOP;
	case 0x14: return SH2OP_MOVBS0;
	case 0x15: return SH2OP_MOVWS0;
	case 0x16: return SH2OP_MOVLS0;
	case 0x17: return SH2OP_MULL;
	case 0x18: return SH2OP_SETT;
	case 0x19: return SH2OP_DIV0U;
	case 0x1a: return SH2OP_STSMACL;
	case 0x1b: return SH2OP_SLEEP;
	case 0x1c: return SH2OP_MOVBL0;
	case 0x1d: return SH2OP_MOVWL0;
	case 0x1e: return SH2OP_MOVLL0;
	case 0x1f: return SH2OP_MAC_L;

	case 0x20: return SH2OP_NOP;
	case 0x21: return SH2OP_NOP;
	case 0x22: return SH2OP_STCVBR;
	case 0x23: return SH2OP_BRAF;
	case 0x24: return SH2OP_MOVBS0;
	case 0x25: return SH2OP_MOVWS0;
	case 0x26: return SH2OP_MOVLS0;
	case 0x27: return SH2OP_MULL;
	case 0x28: return SH2OP_CLRMAC;
	case 0x29: return SH2OP_MOVT;
	case 0x2a: return SH2OP_STSPR;
	case 0x2b: return SH2OP_RTE;
	case 0x2c: return SH2OP_MOVBL0;
	case 0x2d: return SH2OP_MOVWL0;
	case 0x2e: return SH2OP_MOVLL0;
	case 0x2f: return SH2OP_MAC_L;

	case 0x30: return SH2OP_NOP;
	case 0x31: return SH2OP_NOP;
	case 0x32: return SH2OP_NOP;
	case 0x33: return SH2OP_NOP;
	case 0x34: return SH2OP_MOVBS0;
	case 0x35: return SH2OP_MOVWS0;
	case 0x36: return SH2OP_MOVLS0;
	case 0x37: return SH2OP_MULL;
	case 0x38: return SH2OP_NOP;
	case 0x39: return SH2OP_NOP;
	case 0x3a: return SH2OP_NOP;
	case 0x3b: return SH2OP_NOP;
	case 0x3c: return SH2OP_MOVBL0;
	case 0x3d: return SH2OP_MOVWL0;
	case 0x3e: return SH2OP_MOVLL0;
	case 0x3f: return SH2OP_MAC_L;
	}

	return SH2OP_NOP;
}

static UINT8 sh2_opid0001(UINT16 opcode)
{
	return SH2OP_MOVLS4;
}

static UINT8 sh2_opid0010(UINT16 opcode)
{
	switch (opcode & 15)
	{
	case  0: return SH2OP_MOVBS;
	case  1: return SH2OP_MOVWS;
	case  2: return SH2OP_MOVLS;
	case  3: return SH2OP_NOP;
	case  4: return SH2OP_MOVBM;
	case  5: return SH2OP_MOVWM;
	case  6: return SH2OP_MOVLM;
	case  7: return SH2OP_DIV0S;
	case  8: return SH2OP_TST;
	case  9: return SH2OP_AND;
	case 10: return SH2OP_XOR;
	case 11: return SH2OP_OR;
	case 12: return SH2OP_CMPSTR;
	case 13: return SH2OP_XTRCT;
	case 14: return SH2OP_MULU;
	case 15: return SH2OP_MULS;
	}

	return SH2OP_NOP;
}

static UINT8 sh2_opid0011(UINT16 opcode)
{
	switch (opcode & 15)
	{
	case  0: return SH2OP_CMPEQ;
	case  1: return SH2OP_NOP;
	case  2: return SH2OP_CMPHS;
	case  3: return SH2OP_CMPGE;
	case  4: return SH2OP_DIV1;
	case  5: return SH2OP_DMULU;
	case  6: return SH2OP_CMPHI;
	case  7: return SH2OP_CMPGT;
	case  8: return SH2OP_SUB;
	case  9: return SH2OP_NOP;
	case 10: return SH2OP_SUBC;
	case 11: return SH2OP_SUBV;
	case 12: return SH2OP_ADD;
	case 13: return SH2OP_DMULS;
	case 14: return SH2OP_ADDC;
	case 15: return SH2OP_ADDV;
	}

	return SH2OP_NOP;
}

static UINT8 sh2_opid0100(UINT16 opcode)
{
	switch (opcode & 0x3F)
	{
	case 0x00: return SH2OP_SHLL;
	case 0x01: return SH2OP_SHLR;
	case 0x02: return SH2OP_STSMMACH;
	case 0x03: return SH2OP_STCMSR;
	case 0x04: return SH2OP_ROTL;
	case 0x05: return SH2OP_ROTR;
	case 0x06: return SH2OP_LDSMMACH;
	case 0x07: return SH2OP_LDCMSR;
	case 0x08: return SH2OP_SHLL2;
	case 0x09: return SH2OP_SHLR2;
	case 0x0a: return SH2OP_LDSMACH;
	case 0x0b: return SH2OP_JSR;
	case 0x0c: return SH2OP_NOP;
	case 0x0d: return SH2OP_NOP;
	case 0x0e: return SH2OP_LDCSR;
	case 0x0f: return SH2OP_MAC_W;

	case 0x10: return SH2OP_DT;
	case 0x11: return SH2OP_CMPPZ;
	case 0x12: return SH2OP_STSMMACL;
	case 0x13: return SH2OP_STCMGBR;
	case 0x14: return SH2OP_NOP;
	case 0x15: return SH2OP_CMPPL;
	case 0x16: return SH2OP_LDSMMACL;
	case 0x17: return SH2OP_LDCMGBR;
	case 0x18: return SH2OP_SHLL8;
	case 0x19: return SH2OP_SHLR8;
	case 0x1a: return SH2OP_LDSMACL;
	case 0x1b: return SH2OP_TAS;
	case 0x1c: return SH2OP_NOP;
	case 0x1d: return SH2OP_NOP;
	case 0x1e: return SH2OP_LDCGBR;
	case 0x1f: return SH2OP_MAC_W;

	case 0x20: return SH2OP_SHAL;
	case 0x21: return SH2OP_SHAR;
	case 0x22: return SH2OP_STSMPR;
	case 0x23: return SH2OP_STCMVBR;
	case 0x24: return SH2OP_ROTCL;
	case 0x25: return SH2OP_ROTCR;
	case 0x26: return SH2OP_LDSMPR;
	case 0x27: return SH2OP_LDCMVBR;
	case 0x28: return SH2OP_SHLL16;
	case 0x29: return SH2OP_SHLR16;
	case 0x2a: return SH2OP_LDSPR;
	case 0x2b: return SH2OP_JMP;
	case 0x2c: return SH2OP_NOP;
	case 0x2d: return SH2OP_NOP;
	case 0x2e: return SH2OP_LDCVBR;
	case 0x2f: return SH2OP_MAC_W;

	case 0x30: return SH2OP_NOP;
	case 0x31: return SH2OP_NOP;
	case 0x32: return SH2OP_NOP;
	case 0x33: return SH2OP_NOP;
	case 0x34: return SH2OP_NOP;
	case 0x35: return SH2OP_NOP;
	case 0x36: return SH2OP_NOP;
	case 0x37: return SH2OP_NOP;
	case 0x38: return SH2OP_NOP;
	case 0x39: return SH2OP_NOP;
	case 0x3a: return SH2OP_NOP;
	case 0x3b: return SH2OP_NOP;
	case 0x3c: return SH2OP_NOP;
	case 0x3d: return SH2OP_NOP;
	case 0x3e: return SH2OP_NOP;
	case 0x3f: return SH2OP_MAC_W;
	}

	return SH2OP_NOP;
}

static UINT8 sh2_opid0101(UINT16 opcode)
{
	return SH2OP_MOVLL4;
}

static UINT8 sh2_opid0110(UINT16 opcode)
{
	switch (opcode & 15)
	{
	case  0: return SH2OP_MOVBL;
	case  1: return SH2OP_MOVWL;
	case  2: return SH2OP_MOVLL;
	case  3: return SH2OP_MOV;
	case  4: return SH2OP_MOVBP;
	case  5: return SH2OP_MOVWP;
	case  6: return SH2OP_MOVLP;
	case  7: return SH2OP_NOT;
	case  8: return SH2OP_SWAPB;
	case  9: return SH2OP_SWAPW;
	case 10: return SH2OP_NEGC;
	case 11: return SH2OP_NEG;
	case 12: return SH2OP_EXTUB;
	case 13: return SH2OP_EXTUW;
	case 14: return SH2OP_EXTSB;
	case 15: return SH2OP_EXTSW;
	}

	return SH2OP_NOP;
}

static UINT8 sh2_opid0111(UINT16 opcode)
{
	return SH2OP_ADDI;
}

static UINT8 sh2_opid1000(UINT16 opcode)
{
	switch ( opcode  & (15<<8) )
	{
	case  0 << 8: return SH2OP_MOVBS4;
	case  1 << 8: return SH2OP_MOVWS4;
	case  2<< 8: return SH2OP_NOP;
	case  3<< 8: return SH2OP_NOP;
	case  4<< 8: return SH2OP_MOVBL4;
	case  5<< 8: return SH2OP_MOVWL4;
	case  6<< 8: return SH2OP_NOP;
	case  7<< 8: return SH2OP_NOP;
	case  8<< 8: return SH2OP_CMPIM;
	case  9<< 8: return SH2OP_BT;
	case 10<< 8: return SH2OP_NOP;
	case 11<< 8: return SH2OP_BF;
	case 12<< 8: return SH2OP_NOP;
	case 13<< 8: return SH2OP_BTS;
	case 14<< 8: return SH2OP_NOP;
	case 15<< 8: return SH2OP_BFS;
	}

	return SH2OP_NOP;
}


static UINT8 sh2_opid1001(UINT16 opcode)
{
	return SH2OP_MOVWI;
}

static UINT8 sh2_opid1010(UINT16 opcode)
{
	return SH2OP_BRA;
}

static UINT8 sh2_opid1011(UINT16 opcode)
{
	return SH2OP_BSR;
}

static UINT8 sh2_opid1100(UINT16 opcode)
{
	switch (opcode & (15<<8))
	{
	case  0<<8: return SH2OP_MOVBSG;
	case  1<<8: return SH2OP_MOVWSG;
	case  2<<8: return SH2OP_MOVLSG;
	case  3<<8: return SH2OP_TRAPA;
	case  4<<8: return SH2OP_MOVBLG;
	case  5<<8: return SH2OP_MOVWLG;
	case  6<<8: return SH2OP_MOVLLG;
	case  7<<8: return SH2OP_MOVA;
	case  8<<8: return SH2OP_TSTI;
	case  9<<8: return SH2OP_ANDI;
	case 10<<8: return SH2OP_XORI;
	case 11<<8: return SH2OP_ORI;
	case 12<<8: return SH2OP_TSTM;
	case 13<<8: return SH2OP_ANDM;
	case 14<<8: return SH2OP_XORM;
	case 15<<8: return SH2OP_ORM;
	}

	return SH2OP_NOP;
}

static UINT8 sh2_opid1101(UINT16 opcode)
{
	return SH2OP_MOVLI;
}

static UINT8 sh2_opid1110(UINT16 opcode)
{
	return SH2OP_MOVI;
}

static UINT8 sh2_opid1111(UINT16 opcode)
{
	return SH2OP_NOP;
}

static UINT8 sh2_opid(UINT16 opcode)
{
	switch (opcode >> 12)
	{
		case 0x0: return sh2_opid0000(opcode);
		case 0x1: return sh2_opid0001(opcode);
		case 0x2: return sh2_opid0010(opcode);
		case 0x3: return sh2_opid0011(opcode);
		case 0x4: return sh2_opid0100(opcode);
		case 0x5: return sh2_opid0101(opcode);
		case 0x6: return sh2_opid0110(opcode);
		case 0x7: return sh2_opid0111(opcode);
		case 0x8: return sh2_opid1000(opcode);
		case 0x9: return sh2_opid1001(opcode);
		case 0xa: return sh2_opid1010(opcode);
		case 0xb: return sh2_opid1011(opcode);
		case 0xc: return sh2_opid1100(opcode);
		case 0xd: return sh2_opid1101(opcode);
		case 0xe: return sh2_opid1110(opcode);
		case 0xf: return sh2_opid1111(opcode);
	}

	return SH2OP_NOP;
}

// opcode -> instruction, the dispatch is a single switch in Sh2Run()
static UINT8 sh2_optab[0x10000];

static void sh2_build_optab()
{
	for (INT32 i = 0; i < 0x10000; i++)
		sh2_optab[i] = sh2_opid(i);
}

#endif	// USE_JUMPTABLE

/*****************************************************************************
 *  MAME CPU INTERFACE
 *****************************************************************************/

static void sh2_timer_resync(void)
{
	int divider = div_tab[(sh2->m[5] >> 8) & 3];
	UINT64 cur_time = sh2_GetTotalCycles();
	UINT64 add = (cur_time - sh2->frc_base) >> divider;

	if (add > 0)
	{
		if(divider)
			sh2->frc += add;

		sh2->frc_base = cur_time;
	}
}

static void sh2_timer_activate(void)
{
	int max_delta = 0xfffff;
	UINT16 frc;

	//timer_adjust(sh2->timer, attotime_never, 0, attotime_zero);
	sh2->timer_active = 0;
//	sh2->timer_cycles = 0;

	frc = sh2->frc;
	if(!(sh2->m[4] & OCFA)) {
		UINT16 delta = sh2->ocra - frc;
		if(delta < max_delta)
			max_delta = delta;
	}

	if(!(sh2->m[4] & OCFB) && (sh2->ocra <= sh2->ocrb || !(sh2->m[4] & 0x010000))) {
		UINT16 delta = sh2->ocrb - frc;
		if(delta < max_delta)
			max_delta = delta;
	}

	if(!(sh2->m[4] & OVF) && !(sh2->m[4] & 0x010000)) {
		int delta = 0x10000 - frc;
		if(delta < max_delta)
			max_delta = delta;
	}

	if(max_delta != 0xfffff) {
		int divider = div_tab[(sh2->m[5] >> 8) & 3];
		if(divider) {
			max_delta <<= divider;
			sh2->frc_base = sh2_GetTotalCycles();
			
			//timer_adjust(sh2->timer, ATTOTIME_IN_CYCLES(max_delta, sh2->cpu_number), sh2->cpu_number, attotime_zero);
			//bprintf(0, _T("SH2 Timer Actived %d\n"), max_delta);
			
			sh2->timer_active = 1;
			sh2->timer_cycles = max_delta;
			sh2->timer_base = sh2->frc_base;
			
		} else {
			//bprintf(0, _T("SH2.0: Timer event in %d cycles of external clock\n"), max_delta);
		}
	}
}

static void sh2_recalc_irq(void)
{
	int irq = 0, vector = -1;
	int  level;

	// Timer irqs
	if((sh2->m[4]>>8) & sh2->m[4] & (ICF|OCFA|OCFB|OVF))
	{
		level = (sh2->m[0x18] >> 24) & 15;
		if(level > irq)
		{
			int mask = (sh2->m[4]>>8) & sh2->m[4];
			irq = level;
			if(mask & ICF)
				vector = (sh2->m[0x19] >> 8) & 0x7f;
			else if(mask & (OCFA|OCFB))
				vector = sh2->m[0x19] & 0x7f;
			else
				vector = (sh2->m[0x1a] >> 24) & 0x7f;
		}
	}

	// division unit overflow
	if ((sh2->m[0x42] & 3) == 3) {
		level = (sh2->m[0x38] >> 12) & 15;
		if (level > irq) {
			irq = level;
			vector = sh2->m[0x43] & 0x7f;
		}
	}

	// DMA irqs
	if((sh2->m[0x63] & 6) == 6) {
		level = (sh2->m[0x38] >> 8) & 15;
		if(level > irq) {
			irq = level;
			vector = sh2->m[0x68] & 0x7f; // VCRDMA0: vector in bits 6-0
		}
	}

	if((sh2->m[0x67] & 6) == 6) {
		level = (sh2->m[0x38] >> 8) & 15;
		if(level > irq) {
			irq = level;
			vector = sh2->m[0x6a] & 0x7f; // VCRDMA1
		}
	}


	// watchdog interval timer
	if ((pSh2Ext->wdt_csr & 0xc0) == 0x80) {
		level = (sh2->m[0x38] >> 4) & 15;
		if(level > irq) {
			irq = level;
			vector = (sh2->m[0x39] >> 24) & 0x7f;
		}
	}

	// serial interface: receive full, transmit empty, transmit end
	if (sci_link) {
		UINT32 scr = (sh2->m[0] >> 8) & pSh2Ext->sci_ssr;
		level = (sh2->m[0x18] >> 28) & 15;
		if (level > irq && (scr & 0xc4)) {
			irq = level;
			if (scr & 0x40)
				vector = sh2->m[0x18] & 0x7f;			// VCRA: SRXV
			else if (scr & 0x80)
				vector = (sh2->m[0x19] >> 24) & 0x7f;	// VCRB: STXV
			else
				vector = (sh2->m[0x19] >> 16) & 0x7f;	// VCRB: STEV
		}
	}

	sh2->internal_irq_level = irq;
	sh2->internal_irq_vector = vector;
	sh2->test_irq = 1;
	pSh2Ext->slow = 1;
}

// transmit the byte in TDR to the other cpu, if its receiver is enabled
static void sh2_sci_transmit()
{
	int other = (pSh2Ext - Sh2Ext) ^ 1;
	if (other >= nSh2Count) return;

	SH2EXT *ext = Sh2Ext + other;
	if (~ext->sh2.m[0] & 0x1000) return; // RE

	ext->sci_rdr = sh2->m[0] & 0xff;
	ext->sci_ssr |= (ext->sci_ssr & 0x40) ? 0x20 : 0x40; // RDRF, or ORER when not read yet
	pSh2Ext->sci_ssr |= 0x80; // TDRE
	sh2_recalc_irq();

	SH2EXT *cur = pSh2Ext;
	pSh2Ext = ext;
	sh2 = &ext->sh2;
	sh2_recalc_irq();
	pSh2Ext = cur;
	sh2 = &cur->sh2;
}

// software standby initializes the free-running timer, the dma channel controls and part of the watchdog
// (SH7604 manual table 14.3): a capture flag left set must not come back as an interrupt afterwards
static void sh2_standby()
{
	if (!(sh2->m[4] | (sh2->m[5] & 0xffff) | sh2->m[0x63] | sh2->m[0x67] | sh2->m[0x6c])) return;

	sh2_timer_resync();
	sh2->m[4] = 0;
	sh2->m[5] = 0xffff0000;
	sh2->m[6] = 0;
	sh2->frc = 0;
	sh2->ocra = sh2->ocrb = 0xffff;
	sh2->icr = 0;
	pSh2Ext->frt_unread = 0;
	sh2_timer_activate();

	sh2->m[0x63] = 0;
	sh2->m[0x67] = 0;
	sh2->m[0x6c] = 0;
	pSh2Ext->wdt_csr = (pSh2Ext->wdt_csr & 0x07) | 0x18;
	sh2_recalc_irq();
}

static void sh2_wdt_sync()
{
	static const UINT32 wdt_div[8] = { 2, 64, 128, 256, 512, 1024, 4096, 8192 };
	UINT32 now = sh2_GetTotalCycles();

	if (~pSh2Ext->wdt_csr & 0x20) {
		pSh2Ext->wdt_base = now;
		return;
	}

	UINT32 div = wdt_div[pSh2Ext->wdt_csr & 7];
	UINT32 ticks = (now - pSh2Ext->wdt_base) / div;
	pSh2Ext->wdt_base += ticks * div;

	if (pSh2Ext->wdt_cnt + ticks > 0xff) {
		if (~pSh2Ext->wdt_csr & 0x80) pSh2Ext->wdt_ovf_unread = 0x80;
		pSh2Ext->wdt_csr |= 0x80;
		sh2_recalc_irq();
	}
	pSh2Ext->wdt_cnt = (pSh2Ext->wdt_cnt + ticks) & 0xff;
	pSh2Ext->wdt_next = pSh2Ext->wdt_base + (0x100 - pSh2Ext->wdt_cnt) * div;
}

static void sh2_frt_flag(UINT32 f)
{
	pSh2Ext->frt_unread |= f & ~sh2->m[4];
	sh2->m[4] |= f;
}

static void sh2_timer_callback()
{
	UINT16 frc;
//	int cpunum = param;
	//	cpuintrf_push_context(cpunum);
	//bprintf(0, _T(" - timer callback\n"));
	sh2_timer_resync();

	frc = sh2->frc;

	if(frc == sh2->ocrb)
		sh2_frt_flag(OCFB);

	if(frc == 0x0000)
		sh2_frt_flag(OVF);

	if(frc == sh2->ocra)
	{
		sh2_frt_flag(OCFA);

		if(sh2->m[4] & 0x010000)
			sh2->frc = 0;
	}

	sh2_recalc_irq();
	sh2_timer_activate();
//	cpuintrf_pop_context();
}

static void sh2_dmac_callback(int dma)
{
	sh2->m[0x63+4*dma] |= 2;
	sh2_recalc_irq();
}

// one unit transfer, used by the dreq mode (auto request: every step, external request: per DREQ)
static void sh2_dmac_unit(int dma)
{
	UINT32 chcr = sh2->m[0x63+4*dma];
	UINT32 src = sh2->m[0x60+4*dma];
	UINT32 dst = sh2->m[0x61+4*dma];
	INT32 ts = (chcr >> 10) & 3;
	INT32 sm = (chcr >> 12) & 3;
	INT32 dm = (chcr >> 14) & 3;

	switch (ts)
	{
		case 0: WB(dst & AM, RB(src & AM)); break;
		case 1: WW(dst & AM, RW(src & AM)); break;
		case 2: WL(dst & AM, RL(src & AM)); break;
		case 3:
			WL((dst +  0) & AM, RL((src +  0) & AM));
			WL((dst +  4) & AM, RL((src +  4) & AM));
			WL((dst +  8) & AM, RL((src +  8) & AM));
			WL((dst + 12) & AM, RL((src + 12) & AM));
			src += 16;
			sh2->m[0x62+4*dma] = (sh2->m[0x62+4*dma] - 3) & 0xffffff;
			break;
	}

	static const UINT32 ssize[4] = { 1, 2, 4, 0 };
	static const UINT32 dsize[4] = { 1, 2, 4, 16 };
	if (sm == 1) src += ssize[ts];
	if (sm == 2) src -= ssize[ts];
	if (dm == 1) dst += dsize[ts];
	if (dm == 2) dst -= dsize[ts];

	sh2->m[0x60+4*dma] = src;
	sh2->m[0x61+4*dma] = dst;
	sh2->m[0x62+4*dma] = (sh2->m[0x62+4*dma] - 1) & 0xffffff;

	if (sh2->m[0x62+4*dma] == 0) {
		sh2_dmac_callback(dma); // sets TE, raises the irq if enabled
	}
}

// overflow: the quotient is the maximum value if positive, the minimum if negative (SH7604 manual 10.3.3).
// the partial results left when the interrupt is enabled aren't emulated.
static void sh2_div_overflow(INT32 negative)
{
	sh2->m[0x42] |= 1;
	sh2->m[0x44] = 0x7fffffff;
	sh2->m[0x45] = negative ? 0x80000000 : 0x7fffffff;
	sh2_recalc_irq();
}

static void sh2_div64()
{
	INT32 divisor = (INT32)sh2->m[0x40];
	INT64 dividend = (INT64)(((UINT64)sh2->m[0x44] << 32) | sh2->m[0x45]);
	INT32 neg = ((INT32)(sh2->m[0x44] ^ (UINT32)divisor)) < 0;

	// the second case doesn't fit in 64 bits, the host cpu would fault
	if (divisor == 0 || ((UINT64)dividend == ((UINT64)1 << 63) && divisor == -1)) {
		sh2_div_overflow(neg);
		return;
	}

	INT64 q = dividend / divisor;
	if (q != (INT32)q) {
		sh2_div_overflow(neg);
		return;
	}
	sh2->m[0x44] = (UINT32)(dividend % divisor);
	sh2->m[0x45] = (UINT32)q;
}

static void sh2_internal_w(UINT32 offset, UINT32 data, UINT32 mem_mask)
{
	UINT32 old = sh2->m[offset];
	pSh2Ext->slow = 1;
	COMBINE_DATA(sh2->m+offset);

	//  if(offset != 0x20)
	//      logerror("sh2_internal_w:  Write %08x (%x), %08x @ %08x\n", 0xfffffe00+offset*4, offset, data, mem_mask);

	switch( offset )
	{
		// Serial interface
	case 0x00: // SMR, BRR, SCR, TDR
		if (sci_link && (~mem_mask & 0x0000ff00)) {
			if ((old & 0x2000) && (~sh2->m[0] & 0x2000)) pSh2Ext->sci_ssr |= 0x80; // TE cleared: TDRE set
			sh2_recalc_irq();
		}
		break;

	case 0x01: // SSR, RDR
		if (sci_link && (~mem_mask & 0xff000000)) {
			UINT8 ssr = pSh2Ext->sci_ssr;
			UINT8 d = data >> 24;
			pSh2Ext->sci_ssr = (ssr & 0x06) | (d & 0x01) | (ssr & d & 0xf8); // flags can only be cleared
			if ((ssr & 0x80) && (~pSh2Ext->sci_ssr & 0x80)) sh2_sci_transmit();
			sh2_recalc_irq();
		}
		break;

		// Timers
	case 0x04: // TIER, FTCSR, FRC
		if((mem_mask & 0x00ffffff) != 0xffffff)
			sh2_timer_resync();
		//bprintf(0, _T("SH2: TIER write %04x @ %04x\n"), data >> 16, mem_mask>>16);
		// a flag is cleared by writing 0 after it was read as 1 (SH7604 manual 11.2.4): one set in
		// between survives (daytona: the slave's input capture lands inside an ocfa handler's
		// read-modify-write of FTCSR). A write without a read before it clears them all: the ocfa handler
		// of hotgmck writes 0 blindly, and would be called again forever
		sh2->m[4] = (sh2->m[4] & ~(ICF|OCFA|OCFB|OVF)) | (old & (sh2->m[4] | ((pSh2Ext->frt_unread & 1) ? pSh2Ext->frt_unread : 0)) & (ICF|OCFA|OCFB|OVF));
		if ((mem_mask & 0x00ff0000) == 0) pSh2Ext->frt_unread &= ~1;
		COMBINE_DATA(&sh2->frc);
		if((mem_mask & 0x00ffffff) != 0xffffff)
			sh2_timer_activate();
		sh2_recalc_irq();
		break;
	case 0x05: // OCRx, TCR, TOCR
		//bprintf(0, _T("SH2: TCR write %08x @ %08x\n"), data, mem_mask);
		sh2_timer_resync();
		if(sh2->m[5] & 0x10)
			sh2->ocrb = (sh2->ocrb & (mem_mask >> 16)) | ((data & ~mem_mask) >> 16);
		else
			sh2->ocra = (sh2->ocra & (mem_mask >> 16)) | ((data & ~mem_mask) >> 16);
		sh2_timer_activate();
		break;

	case 0x06: // ICR
		break;

		// Interrupt vectors
	case 0x18: // IPRB, VCRA
	case 0x19: // VCRB, VCRC
	case 0x1a: // VCRD
		sh2_recalc_irq();
		break;

		// DMA
	case 0x1c: // DRCR0, DRCR1
		break;

		// Watchdog
	case 0x20: // WTCNT, RSTCSR
		if ((mem_mask & 0xffff0000) == 0) { // word writes with a key
			UINT32 w = (data >> 16) & 0xffff;
			sh2_wdt_sync();
			if ((w >> 8) == 0xa5) {
				// OVF is cleared by reading it as 1, then writing 0 (SH7604 manual 12.2.2)
				pSh2Ext->wdt_csr = (pSh2Ext->wdt_csr & (pSh2Ext->wdt_ovf_unread | w) & 0x80) | (w & 0x67) | 0x18;
				if (~w & 0x20) pSh2Ext->wdt_cnt = 0; // TME = 0: the counter is cleared
				pSh2Ext->wdt_base = sh2_GetTotalCycles();
				sh2_wdt_sync();
				sh2_recalc_irq();
			} else if ((w >> 8) == 0x5a) {
				pSh2Ext->wdt_cnt = w & 0xff;
				pSh2Ext->wdt_base = sh2_GetTotalCycles();
				sh2_wdt_sync();
			}
		}
		break;

		// Standby and cache
	case 0x24: // SBYCR, CCR
		break;

		// Interrupt vectors cont.
	case 0x38: // ICR, IRPA
		break;
	case 0x39: // VCRWDT
		break;

		// Division box
	case 0x40: // DVSR
		break;
	case 0x41: // DVDNT: 32/32 division
		{
			INT32 a = sh2->m[0x41];
			INT32 b = sh2->m[0x40];
			if (b == 0) {
				sh2_div_overflow(a < 0);
			} else if (a == (INT32)0x80000000 && b == -1) {
				sh2_div_overflow(0); // the host cpu would fault
			} else {
				sh2->m[0x45] = a / b;
				sh2->m[0x44] = a % b;
			}
			break;
		}
	case 0x42: // DVCR
		// OVF (bit 0) can only be cleared, OVFIE is bit 1 (manual 10.2.3)
		sh2->m[0x42] = (sh2->m[0x42] & 2) | (old & sh2->m[0x42] & 1);
		sh2_recalc_irq();
		break;
	case 0x43: // VCRDIV
		sh2_recalc_irq();
		break;
	case 0x44: // DVDNTH
		break;
	case 0x45: // DVDNTL: 64/32 division
		sh2_div64();
		break;

		// DMA controller
	case 0x60: // SAR0
	case 0x61: // DAR0
		break;
	case 0x62: // DTCR0
		sh2->m[0x62] &= 0xffffff;
		break;
	case 0x63: // CHCR0
		sh2->m[0x63] = (sh2->m[0x63] & ~2) | (old & sh2->m[0x63] & 2);
		sh2_recalc_irq();
		break;
	case 0x64: // SAR1
	case 0x65: // DAR1
		break;
	case 0x66: // DTCR1
		sh2->m[0x66] &= 0xffffff;
		break;
	case 0x67: // CHCR1
		sh2->m[0x67] = (sh2->m[0x67] & ~2) | (old & sh2->m[0x67] & 2);
		sh2_recalc_irq();
		break;
	case 0x68: // VCRDMA0
	case 0x6a: // VCRDMA1
		sh2_recalc_irq();
		break;
	case 0x6c: // DMAOR
		sh2->m[0x6c] = (sh2->m[0x6c] & ~6) | (old & sh2->m[0x6c] & 6);
		break;

		// Bus controller
	case 0x78: // BCR1
	case 0x79: // BCR2
	case 0x7a: // WCR
	case 0x7b: // MCR
	case 0x7c: // RTCSR
	case 0x7d: // RTCNT
	case 0x7e: // RTCOR
		break;

	default:
		//logerror("sh2_internal_w:  Unmapped write %08x, %08x @ %08x\n", 0xfffffe00+offset*4, data, mem_mask);
		break;
	}
}

static UINT32 sh2_internal_r(UINT32 offset, UINT32 mask)
{
	pSh2Ext->slow = 1;
	//  logerror("sh2_internal_r:  Read %08x (%x) @ %08x\n", 0xfffffe00+offset*4, offset, mem_mask);
	//bprintf(0, _T("sh2_internal_r:  Read %08x (%x) @ %08x\n"), 0xfffffe00+offset*4, offset, mem_mask);
	
	switch( offset )
	{
	case 0x01: // SSR, RDR
		if (sci_link) return (pSh2Ext->sci_ssr << 24) | (pSh2Ext->sci_rdr << 16) | (sh2->m[1] & 0xffff);
		break;

	case 0x04: // TIER, FTCSR, FRC
		sh2_timer_resync();
		if ((mask & 0x00ff0000) == 0) pSh2Ext->frt_unread = 1;
		return (sh2->m[4] & 0xffff0000) | sh2->frc;
	case 0x05: // OCRx, TCR, TOCR
		if(sh2->m[5] & 0x10)
			return (sh2->ocrb << 16) | (sh2->m[5] & 0xffff);
		else
			return (sh2->ocra << 16) | (sh2->m[5] & 0xffff);
	case 0x06: // ICR
		return sh2->icr << 16;

	case 0x38: // ICR, IPRA
//		return (sh2->m[0x38] & 0x7fffffff) | (sh2->nmi_line_state == ASSERT_LINE ? 0 : 0x80000000);
		return (sh2->m[0x38] & 0x7fffffff) | 0x80000000;

	case 0x78: // BCR1
		return (pSh2Ext->is_slave ? 0x00008000 : 0) | (sh2->m[0x78] & 0x7fff);
		//return 0;

	case 0x41: // dvdntl mirrors
	case 0x47:
		return sh2->m[0x45];

	case 0x46: // dvdnth mirror
		return sh2->m[0x44];

	case 0x20: // WTCSR, WTCNT, RSTCSR
		sh2_wdt_sync();
		if ((mask & 0xff000000) == 0) pSh2Ext->wdt_ovf_unread = 0;
		return (pSh2Ext->wdt_csr << 24) | (pSh2Ext->wdt_cnt << 16) | 0x1f;
	}
	return sh2->m[offset];
}

// -------------------------------------------------------

// no interrupt is taken right after LDC, LDC.L, LDS, LDS.L, STC, STC.L, STS or STS.L: the next instruction
// runs first (SH-1/SH-2 programming manual, interrupt disabled instructions)
static inline INT32 sh2_irq_inhibit(UINT16 op)
{
	if ((op & 0xf000) == 0x0000) {
		UINT32 lo = op & 0xf0ff;
		return lo == 0x0002 || lo == 0x0012 || lo == 0x0022 || lo == 0x000a || lo == 0x001a || lo == 0x002a;
	}
	if ((op & 0xf000) == 0x4000 && ((op >> 4) & 0xf) <= 2) {
		UINT32 l = op & 0xf;
		return l == 0x2 || l == 0x3 || l == 0x6 || l == 0x7 || l == 0xa || l == 0xe;
	}
	return 0;
}

static inline int sh2_is_branch(UINT16 op)
{
	switch (op & 0xf000) {
		case 0x0000: return (op & 0xf0df) == 0x0003 || (op & 0xffdf) == 0x000b; // bsrf, braf, rts, rte
		case 0x4000: return (op & 0xf0df) == 0x400b;                           // jsr, jmp
		case 0x8000: return (op & 0xf900) == 0x8900;                           // bt, bf, bt/s, bf/s
		case 0xa000:
		case 0xb000: return 1;                                                  // bra, bsr
		case 0xc000: return (op & 0xff00) == 0xc300;                           // trapa
	}
	return 0;
}

// while suspended (Sh2BurnUntilInt) nothing happens until an internal timer (frt, wdt) fires:
// returns the number of empty steps before the next event or the end of the run
static INT32 sh2_suspend_skip()
{
	INT32 eat = sh2->sh2_eat_cycles;
	if (eat <= 0) return 0;

	// dma transfers go on while the cpu is suspended
	if ((sh2->m[0x6c] & 7) == 1 && ((sh2->m[0x63] & 3) == 1 || (sh2->m[0x67] & 3) == 1)) return 0;

	INT32 steps = (sh2->sh2_icount + eat - 1) / eat;
	UINT32 now = sh2_GetTotalCycles();

	// checked before the step's cycles are counted
	if (pSh2Ext->wdt_csr & 0x20) {
		INT32 d = (INT32)(pSh2Ext->wdt_next - now);
		if (d <= 0) return 0;
		INT32 k = (d + eat - 1) / eat;
		if (k < steps) steps = k;
	}

	// checked after the step's cycles are counted
	if (sh2->timer_active) {
		UINT32 e = now - sh2->timer_base;
		if (e >= sh2->timer_cycles) return 0;
		UINT32 k = (sh2->timer_cycles - e + eat - 1) / eat - 1;
		if (k < (UINT32)steps) steps = k;
	}

	return steps;
}

// checks that a loop running from pc to last never writes to memory and never leaves this range
static INT32 sh2_idle_loop_ok(UINT32 pc, UINT32 last)
{
	// code fetched through a handler can't be checked
	if ((uintptr_t)pSh2Ext->MemMap[((pc & AM) >> SH2_SHIFT) + SH2_WADD * 2] < SH2_MAXHANDLER) return 0;
	if ((uintptr_t)pSh2Ext->MemMap[((last & AM) >> SH2_SHIFT) + SH2_WADD * 2] < SH2_MAXHANDLER) return 0;

	for (UINT32 a = pc; a <= last; a += 2) {
		UINT16 op = OPRW(a & AM);
		INT32 bad = 0, disp = 0, branch = 0;

		switch (op >> 12) {
			case 0x0: bad = ((op & 0x0f) >= 3 && (op & 0x0f) <= 6) || (op & 0xff) == 0x0b || (op & 0xff) == 0x1b || (op & 0xff) == 0x2b; break; // stores, bsrf, braf, rts, sleep, rte
			case 0x1: bad = 1; break;
			case 0x2: bad = (op & 0x0f) <= 6; break;
			case 0x4: switch (op & 0xff) { case 0x02: case 0x03: case 0x12: case 0x13: case 0x22: case 0x23: case 0x0b: case 0x1b: case 0x2b: bad = 1; } break; // sts.l/stc.l @-rn, jsr, tas.b, jmp
			case 0x8:
				switch ((op >> 8) & 0x0f) {
					case 0x0: case 0x1: bad = 1; break;
					case 0x9: case 0xb: case 0xd: case 0xf: branch = 1; disp = (INT8)(op & 0xff); break;
				}
				break;
			case 0xa: branch = 1; disp = ((INT32)((UINT32)op << 20)) >> 20; break;
			case 0xb: bad = 1; break;
			case 0xc: bad = ((op >> 8) & 0x0f) <= 3 || ((op >> 8) & 0x0f) >= 0x0d; break;
			case 0xf: bad = 1; break;
		}

		if (branch) {
			UINT32 t = a + 4 + disp * 2;
			if (t < pc || t > last) bad = 1;
		}
		if (bad) return 0;
	}

	return 1;
}

static void sh2_idle_store(SH2IDLE *l)
{
	memcpy(l->regs, sh2->r, 16 * sizeof(UINT32));
	l->regs[16] = sh2->sr; l->regs[17] = sh2->gbr; l->regs[18] = sh2->vbr; l->regs[19] = sh2->pr;
	l->regs[20] = sh2->mach; l->regs[21] = sh2->macl;
	l->pc = sh2->ppc;
	l->gen = pSh2Ext->idle_gen;
	l->touched = sh2_mem_touched;
	l->icount = sh2->sh2_icount;
	l->total = sh2->sh2_total_cycles;
}

// called after a short backward branch, the loop runs from target to last. the state is
// compared with the one saved at the previous iteration: when the loop read only direct mapped
// memory, wrote nothing, wasn't left and every register is unchanged, the following iterations
// do exactly the same until an interrupt, a timer or the end of the run (other cpus and
// devices don't run meanwhile). those are skipped, the last ones before the event are run.
#if defined(__GNUC__)
__attribute__((noinline))
#endif
static void sh2_idle_check(UINT32 last)
{
	SH2EXT *e = pSh2Ext;
	INT32 slot = SH2_IDLE_SLOT(sh2->ppc);
	SH2IDLE *l = &e->idle[slot];
	UINT32 target = sh2->pc;

	// dma (memory changed by something else than the cpu) or interrupt pending
	if (sh2->test_irq || (((sh2->m[0x6c] & 7) == 1) && ((sh2->m[0x63] & 3) == 1 || (sh2->m[0x67] & 3) == 1))) {
		l->gen = e->idle_gen - 1;
		e->idle_wait[slot] = 32;
		return;
	}

	if (l->pc != sh2->ppc || l->gen != e->idle_gen) {
		sh2_idle_store(l);
		e->idle_wait[slot] = 0;
		return;
	}

	if (l->touched != sh2_mem_touched || memcmp(sh2->r, l->regs, 16 * sizeof(UINT32)) != 0 ||
		l->regs[16] != sh2->sr || l->regs[17] != sh2->gbr || l->regs[18] != sh2->vbr || l->regs[19] != sh2->pr ||
		l->regs[20] != sh2->mach || l->regs[21] != sh2->macl || l->icount <= sh2->sh2_icount || !sh2_idle_loop_ok(target, last)) {
		// not an idle loop, the next checks are delayed
		l->gen = e->idle_gen - 1;
		e->idle_wait[slot] = 256;
		return;
	}

	INT32 di = l->icount - sh2->sh2_icount;
	UINT32 dt = sh2->sh2_total_cycles - l->total;
	INT32 k = (sh2->sh2_icount - 1) / di - 1;
	UINT32 now = sh2_GetTotalCycles();

	if (e->wdt_csr & 0x20) {
		INT32 d = (INT32)(e->wdt_next - now);
		INT32 kw = (d - 1) / di - 1;
		if (kw < k) k = kw;
	}

	if (sh2->timer_active) {
		UINT32 el = now - sh2->timer_base;
		INT32 kt = (el >= sh2->timer_cycles) ? -1 : (INT32)((sh2->timer_cycles - el - 1) / di) - 1;
		if (kt < k) k = kt;
	}

	if (k > 0) {
		sh2->sh2_icount -= k * di;
		sh2->sh2_total_cycles += k * dt;
	}

	sh2_idle_store(l);
	e->idle_wait[slot] = 0;
}

// the per instruction checks (interrupts, watchdog, dma, frt) are only needed when
// something happens (slow) or when the next timer event can be reached (event_icount)
static void sh2_update_events()
{
	pSh2Ext->slow = pSh2Ext->suspend || sh2->test_irq || sh2->end_run;

	if ((sh2->m[0x6c] & 7) == 1) {
		for (INT32 c = 0; c < 2; c++) {
			UINT32 chcr = sh2->m[0x63+4*c];
			if ((chcr & 3) == 1 && ((chcr & 0x200) || pSh2Ext->dreq[c] || pSh2Ext->dreq_pulse[c])) pSh2Ext->slow = 1; // a dma unit runs at the next step
		}
	}

	UINT32 now = sh2_GetTotalCycles();
	INT64 r = 0x7fffffff;

	if (pSh2Ext->wdt_csr & 0x20) {
		INT64 d = (INT32)(pSh2Ext->wdt_next - now);
		if (d < r) r = d;
	}

	if (sh2->timer_active) {
		UINT32 el = now - sh2->timer_base;
		INT64 d = (el >= sh2->timer_cycles) ? 0 : (INT64)(sh2->timer_cycles - el);
		if (d < r) r = d;
	}

	INT64 ev = (INT64)sh2->sh2_icount - r;
	if (ev < -0x40000000) ev = -0x40000000;
	pSh2Ext->event_icount = (INT32)ev;
}

int Sh2Run(int cycles)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2Run called without init\n"));
#endif

	sh2->sh2_icount = cycles;
	sh2->sh2_cycles_to_run = cycles;
	sh2->end_run = 0;

	pSh2Ext->idle_gen++;
	pSh2Ext->slow = 1;

	for (;;)
	{
		if (pSh2Ext->slow && pSh2Ext->suspend) {
			pSh2Ext->last_op = 0;
			if (!sh2->test_irq) {
				INT32 skip = sh2_suspend_skip();
				if (skip > 0) {
					sh2->sh2_total_cycles += skip;
					sh2->sh2_icount -= skip * sh2->sh2_eat_cycles;
					if (sh2->sh2_icount > 0 && !sh2->end_run) continue;
					break;
				}
			}
		} else {
			UINT16 opcode;

			int in_slot = 0;
			if (sh2->delay) {
				opcode = cpu_readop16(sh2->delay & AM);
				change_pc(sh2->pc & AM);
				sh2->delay = 0;
				in_slot = 1;
			} else {
				opcode = cpu_readop16(sh2->pc & AM);
				sh2->pc += 2;
			}

			sh2->ppc = sh2->pc;
			pSh2Ext->last_op = opcode;

			if (in_slot && sh2_is_branch(opcode)) {
				// the delayed branch target is saved, the handler returns there
				sh2->r[15] -= 4;
				WL(sh2->r[15], sh2->sr);
				sh2->r[15] -= 4;
				WL(sh2->r[15], sh2->pc);
				sh2->pc = RL(sh2->vbr + 6 * 4);
				change_pc(sh2->pc & AM);
			}
			else
			switch (sh2_optab[opcode])
			{
				case SH2OP_NOP: NOP(); break;
				case SH2OP_STCSR: STCSR(Rn); break;
				case SH2OP_BSRF: BSRF(Rn); break;
				case SH2OP_MOVBS0: MOVBS0(Rm, Rn); break;
				case SH2OP_MOVWS0: MOVWS0(Rm, Rn); break;
				case SH2OP_MOVLS0: MOVLS0(Rm, Rn); break;
				case SH2OP_MULL: MULL(Rm, Rn); break;
				case SH2OP_CLRT: CLRT(); break;
				case SH2OP_STSMACH: STSMACH(Rn); break;
				case SH2OP_RTS: RTS(); break;
				case SH2OP_MOVBL0: MOVBL0(Rm, Rn); break;
				case SH2OP_MOVWL0: MOVWL0(Rm, Rn); break;
				case SH2OP_MOVLL0: MOVLL0(Rm, Rn); break;
				case SH2OP_MAC_L: MAC_L(Rm, Rn); break;
				case SH2OP_STCGBR: STCGBR(Rn); break;
				case SH2OP_SETT: SETT(); break;
				case SH2OP_DIV0U: DIV0U(); break;
				case SH2OP_STSMACL: STSMACL(Rn); break;
				case SH2OP_SLEEP: SLEEP(); break;
				case SH2OP_STCVBR: STCVBR(Rn); break;
				case SH2OP_BRAF: BRAF(Rn); break;
				case SH2OP_CLRMAC: CLRMAC(); break;
				case SH2OP_MOVT: MOVT(Rn); break;
				case SH2OP_STSPR: STSPR(Rn); break;
				case SH2OP_RTE: RTE(); break;
				case SH2OP_MOVLS4: MOVLS4(Rm, opcode & 0x0f, Rn); break;
				case SH2OP_MOVBS: MOVBS(Rm, Rn); break;
				case SH2OP_MOVWS: MOVWS(Rm, Rn); break;
				case SH2OP_MOVLS: MOVLS(Rm, Rn); break;
				case SH2OP_MOVBM: MOVBM(Rm, Rn); break;
				case SH2OP_MOVWM: MOVWM(Rm, Rn); break;
				case SH2OP_MOVLM: MOVLM(Rm, Rn); break;
				case SH2OP_DIV0S: DIV0S(Rm, Rn); break;
				case SH2OP_TST: TST(Rm, Rn); break;
				case SH2OP_AND: AND(Rm, Rn); break;
				case SH2OP_XOR: XOR(Rm, Rn); break;
				case SH2OP_OR: OR(Rm, Rn); break;
				case SH2OP_CMPSTR: CMPSTR(Rm, Rn); break;
				case SH2OP_XTRCT: XTRCT(Rm, Rn); break;
				case SH2OP_MULU: MULU(Rm, Rn); break;
				case SH2OP_MULS: MULS(Rm, Rn); break;
				case SH2OP_CMPEQ: CMPEQ(Rm, Rn); break;
				case SH2OP_CMPHS: CMPHS(Rm, Rn); break;
				case SH2OP_CMPGE: CMPGE(Rm, Rn); break;
				case SH2OP_DIV1: DIV1(Rm, Rn); break;
				case SH2OP_DMULU: DMULU(Rm, Rn); break;
				case SH2OP_CMPHI: CMPHI(Rm, Rn); break;
				case SH2OP_CMPGT: CMPGT(Rm, Rn); break;
				case SH2OP_SUB: SUB(Rm, Rn); break;
				case SH2OP_SUBC: SUBC(Rm, Rn); break;
				case SH2OP_SUBV: SUBV(Rm, Rn); break;
				case SH2OP_ADD: ADD(Rm, Rn); break;
				case SH2OP_DMULS: DMULS(Rm, Rn); break;
				case SH2OP_ADDC: ADDC(Rm, Rn); break;
				case SH2OP_ADDV: ADDV(Rm, Rn); break;
				case SH2OP_SHLL: SHLL(Rn); break;
				case SH2OP_SHLR: SHLR(Rn); break;
				case SH2OP_STSMMACH: STSMMACH(Rn); break;
				case SH2OP_STCMSR: STCMSR(Rn); break;
				case SH2OP_ROTL: ROTL(Rn); break;
				case SH2OP_ROTR: ROTR(Rn); break;
				case SH2OP_LDSMMACH: LDSMMACH(Rn); break;
				case SH2OP_LDCMSR: LDCMSR(Rn); break;
				case SH2OP_SHLL2: SHLL2(Rn); break;
				case SH2OP_SHLR2: SHLR2(Rn); break;
				case SH2OP_LDSMACH: LDSMACH(Rn); break;
				case SH2OP_JSR: JSR(Rn); break;
				case SH2OP_LDCSR: LDCSR(Rn); break;
				case SH2OP_MAC_W: MAC_W(Rm, Rn); break;
				case SH2OP_DT: DT(Rn); break;
				case SH2OP_CMPPZ: CMPPZ(Rn); break;
				case SH2OP_STSMMACL: STSMMACL(Rn); break;
				case SH2OP_STCMGBR: STCMGBR(Rn); break;
				case SH2OP_CMPPL: CMPPL(Rn); break;
				case SH2OP_LDSMMACL: LDSMMACL(Rn); break;
				case SH2OP_LDCMGBR: LDCMGBR(Rn); break;
				case SH2OP_SHLL8: SHLL8(Rn); break;
				case SH2OP_SHLR8: SHLR8(Rn); break;
				case SH2OP_LDSMACL: LDSMACL(Rn); break;
				case SH2OP_TAS: TAS(Rn); break;
				case SH2OP_LDCGBR: LDCGBR(Rn); break;
				case SH2OP_SHAL: SHAL(Rn); break;
				case SH2OP_SHAR: SHAR(Rn); break;
				case SH2OP_STSMPR: STSMPR(Rn); break;
				case SH2OP_STCMVBR: STCMVBR(Rn); break;
				case SH2OP_ROTCL: ROTCL(Rn); break;
				case SH2OP_ROTCR: ROTCR(Rn); break;
				case SH2OP_LDSMPR: LDSMPR(Rn); break;
				case SH2OP_LDCMVBR: LDCMVBR(Rn); break;
				case SH2OP_SHLL16: SHLL16(Rn); break;
				case SH2OP_SHLR16: SHLR16(Rn); break;
				case SH2OP_LDSPR: LDSPR(Rn); break;
				case SH2OP_JMP: JMP(Rn); break;
				case SH2OP_LDCVBR: LDCVBR(Rn); break;
				case SH2OP_MOVLL4: MOVLL4(Rm, opcode & 0x0f, Rn); break;
				case SH2OP_MOVBL: MOVBL(Rm, Rn); break;
				case SH2OP_MOVWL: MOVWL(Rm, Rn); break;
				case SH2OP_MOVLL: MOVLL(Rm, Rn); break;
				case SH2OP_MOV: MOV(Rm, Rn); break;
				case SH2OP_MOVBP: MOVBP(Rm, Rn); break;
				case SH2OP_MOVWP: MOVWP(Rm, Rn); break;
				case SH2OP_MOVLP: MOVLP(Rm, Rn); break;
				case SH2OP_NOT: NOT(Rm, Rn); break;
				case SH2OP_SWAPB: SWAPB(Rm, Rn); break;
				case SH2OP_SWAPW: SWAPW(Rm, Rn); break;
				case SH2OP_NEGC: NEGC(Rm, Rn); break;
				case SH2OP_NEG: NEG(Rm, Rn); break;
				case SH2OP_EXTUB: EXTUB(Rm, Rn); break;
				case SH2OP_EXTUW: EXTUW(Rm, Rn); break;
				case SH2OP_EXTSB: EXTSB(Rm, Rn); break;
				case SH2OP_EXTSW: EXTSW(Rm, Rn); break;
				case SH2OP_ADDI: ADDI(opcode & 0xff, Rn); break;
				case SH2OP_MOVBS4: MOVBS4(opcode & 0x0f, Rm); break;
				case SH2OP_MOVWS4: MOVWS4(opcode & 0x0f, Rm); break;
				case SH2OP_MOVBL4: MOVBL4(Rm, opcode & 0x0f); break;
				case SH2OP_MOVWL4: MOVWL4(Rm, opcode & 0x0f); break;
				case SH2OP_CMPIM: CMPIM(opcode & 0xff); break;
				case SH2OP_BT: BT(opcode & 0xff); break;
				case SH2OP_BF: BF(opcode & 0xff); break;
				case SH2OP_BTS: BTS(opcode & 0xff); break;
				case SH2OP_BFS: BFS(opcode & 0xff); break;
				case SH2OP_MOVWI: MOVWI(opcode & 0xff, Rn); break;
				case SH2OP_BRA: BRA(opcode & 0xfff); break;
				case SH2OP_BSR: BSR(opcode & 0xfff); break;
				case SH2OP_MOVBSG: MOVBSG(opcode & 0xff); break;
				case SH2OP_MOVWSG: MOVWSG(opcode & 0xff); break;
				case SH2OP_MOVLSG: MOVLSG(opcode & 0xff); break;
				case SH2OP_TRAPA: TRAPA(opcode & 0xff); break;
				case SH2OP_MOVBLG: MOVBLG(opcode & 0xff); break;
				case SH2OP_MOVWLG: MOVWLG(opcode & 0xff); break;
				case SH2OP_MOVLLG: MOVLLG(opcode & 0xff); break;
				case SH2OP_MOVA: MOVA(opcode & 0xff); break;
				case SH2OP_TSTI: TSTI(opcode & 0xff); break;
				case SH2OP_ANDI: ANDI(opcode & 0xff); break;
				case SH2OP_XORI: XORI(opcode & 0xff); break;
				case SH2OP_ORI: ORI(opcode & 0xff); break;
				case SH2OP_TSTM: TSTM(opcode & 0xff); break;
				case SH2OP_ANDM: ANDM(opcode & 0xff); break;
				case SH2OP_XORM: XORM(opcode & 0xff); break;
				case SH2OP_ORM: ORM(opcode & 0xff); break;
				case SH2OP_MOVLI: MOVLI(opcode & 0xff, Rn); break;
				case SH2OP_MOVI: MOVI(opcode & 0xff, Rn); break;
			}

			if (!pSh2Ext->slow && sh2->sh2_icount - sh2->sh2_eat_cycles > pSh2Ext->event_icount) {
				sh2->sh2_total_cycles++;
				sh2->sh2_icount -= sh2->sh2_eat_cycles;
				if (sh2->sh2_icount > 0) continue;
				break;
			}
		}

		if(sh2->test_irq && !sh2->delay && !sh2_irq_inhibit(pSh2Ext->last_op))
		{
			CHECK_PENDING_IRQ(/*"mame_sh2_execute"*/);
			sh2->test_irq = 0;
		}

		if ((pSh2Ext->wdt_csr & 0x20) && (INT32)(sh2_GetTotalCycles() - pSh2Ext->wdt_next) >= 0) {
			sh2_wdt_sync();
		}

		// dma: one unit per step (auto request) or per external request
		if ((sh2->m[0x6c] & 7) == 1) {
			for (INT32 c = 0; c < 2; c++) {
				UINT32 chcr = sh2->m[0x63+4*c];
				if ((chcr & 3) == 1 && ((chcr & 0x200) || pSh2Ext->dreq[c] || pSh2Ext->dreq_pulse[c])) { // DE, !TE, AR or DREQ
					pSh2Ext->dreq_pulse[c] = 0;
					sh2_dmac_unit(c);
					break;
				}
			}
		}

		sh2->sh2_total_cycles++;
		sh2->sh2_icount -= sh2->sh2_eat_cycles;
		
		// timer check
		
		{
			unsigned int cy = sh2_GetTotalCycles();


			if ( sh2->timer_active )
				if ((cy - sh2->timer_base) >= sh2->timer_cycles)
					sh2_timer_callback();
		}

		sh2_update_events();

		if (sh2->sh2_icount <= 0 || sh2->end_run) break;
	}

	cycles = cycles - sh2->sh2_icount;

	sh2->cycle_counts += cycles;
	
	sh2->sh2_cycles_to_run = sh2->sh2_icount = 0;

	return cycles;
}

static void Sh2SetIRQLine_Internal(const int line, int state)
{
	INT32 hold = 0;
	if (state == CPU_IRQSTATUS_HOLD) {
		state = CPU_IRQSTATUS_ACK;
		hold = 1;
	}

	if (sh2->irq_line_state[line] == state) return;
	sh2->irq_line_state[line] = state;

	if( state == CPU_IRQSTATUS_NONE ) {
		// LOG(("SH-2 #%d cleared irq #%d\n", cpu_getactivecpu(), line));
		sh2->pending_irq &= ~(1 << line);
		sh2->irq_line_hold[line] = 0;
	} else {
		//LOG(("SH-2 #%d assert irq #%d\n", cpu_getactivecpu(), line));
		sh2->pending_irq |= 1 << line;
		sh2->irq_line_hold[line] = hold;

		if(sh2->delay || sh2_in_exception || sh2_irq_inhibit(pSh2Ext->last_op)) {
			sh2->test_irq = 1;
			pSh2Ext->slow = 1;
		} else
			CHECK_PENDING_IRQ(/*"sh2_set_irq_line"*/);

		pSh2Ext->suspend = 0;
	}

}

void Sh2SetIRQLine(const int line, const int state)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetIRQLine called without init\n"));
#endif

	switch (state) {
		case CPU_IRQSTATUS_AUTO:
			Sh2SetIRQLine_Internal(line, CPU_IRQSTATUS_ACK);
			Sh2Run(0);
			Sh2SetIRQLine_Internal(line, CPU_IRQSTATUS_NONE);
			break;

    	default:
			Sh2SetIRQLine_Internal(line, state);
			break;
	}
}

unsigned int Sh2GetPC(int)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2GetPC called without init\n"));
#endif

	return (sh2->delay) ? (sh2->delay & AM) : (sh2->pc & AM);
}

void Sh2SetDreq(int i, int channel, int state)
{
	Sh2Ext[i].dreq[channel] = state;
	Sh2Ext[i].slow = 1;
}

void Sh2PulseDreq(int i, int channel)
{
	Sh2Ext[i].dreq_pulse[channel] = 1;
	Sh2Ext[i].slow = 1;
}

// FTI edge: FRC is copied to ICR and ICF is set
static void sh2_frt_capture()
{
	sh2_timer_resync();
	sh2->icr = sh2->frc;
	sh2_frt_flag(ICF);
	sh2_recalc_irq();

	if (sh2->m[4] & 0x80000000) // TIER.ICIE
		pSh2Ext->suspend = 0;
}

static void sh2_frt_input(int i, int state, int pulse)
{
	SH2EXT *cur = pSh2Ext;
	pSh2Ext = Sh2Ext + i;
	sh2 = &pSh2Ext->sh2;

	if (pulse) {
		// a pulse holds both edges, whatever TCR.IEDG selects
		sh2_frt_capture();
	} else {
		state = state ? 1 : 0;
		if (sh2->frt_input != state) {
			sh2->frt_input = state;
			if (state == (INT32)((sh2->m[5] >> 15) & 1)) // TCR.IEDG: 0 falling, 1 rising
				sh2_frt_capture();
		}
	}

	pSh2Ext = cur;
	sh2 = (cur) ? &cur->sh2 : NULL;
}

void Sh2SetFTI(int i, int state)
{
	sh2_frt_input(i, state, 0);
}

void Sh2PulseFTI(int i)
{
	sh2_frt_input(i, 0, 1);
}

void Sh2SetSlaveMode(int i, int slave)
{
	Sh2Ext[i].is_slave = slave;
}

void Sh2SetIRQVectorCallback(int i, int (*cb)(int line))
{
	Sh2Ext[i].irq_vector_cb = cb;
}

void Sh2SetSciLink(int link)
{
	sci_link = link;
}

void Sh2SetGBR(unsigned int i)
{
	sh2->gbr = i;
}

void Sh2SetVBR(unsigned int i)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2SetVBR called without init\n"));
#endif

	sh2->vbr = i;
}

void Sh2BurnUntilInt(int)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2BurnUntilInt called without init\n"));
#endif

	pSh2Ext->suspend = 1;
	pSh2Ext->slow = 1;
}

void Sh2StopRun()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2StopRun called without init\n"));
#endif

	sh2->end_run = 1;
	pSh2Ext->slow = 1;
}

INT32 Sh2TotalCycles()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2TotalCycles called without init\n"));
#endif

	return sh2->sh2_total_cycles;
}

void Sh2NewFrame()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2NewFrame called without init\n"));
#endif

	sh2->sh2_total_cycles = 0;
}

void Sh2BurnCycles(int cycles)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2BurnCycles called without init\n"));
#endif

	sh2->sh2_icount -= cycles;
	sh2->sh2_total_cycles += cycles;
}

void Sh2Idle(int cycles)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2Idle called without init\n"));
#endif

	sh2->sh2_total_cycles += cycles;
	sh2->cycle_counts += cycles;
	pSh2Ext->slow = 1;
}

void __fastcall Sh2WriteByte(unsigned int a, unsigned char d)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2WriteByte called without init\n"));
#endif

	WB(a, d);
}


unsigned char __fastcall Sh2ReadByte(unsigned int a)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2ReadByte called without init\n"));
#endif

	return RB(a);
}

void Sh2Reset()
{
	Sh2Reset(RL(0), RL(4));
}

#include "state.h"

int Sh2Scan(int nAction)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_SH2Initted) bprintf(PRINT_ERROR, _T("Sh2Scan called without init\n"));
#endif

	if (nAction & ACB_DRIVER_DATA) {
		char szText[] = "SH2 #0";

		for (int i = 0; i < nSh2Count; i++) {
			struct BurnArea ba;

			szText[5] = '0' + i;

			memset(&ba, 0, sizeof(ba));
			ba.Data	  = &Sh2Ext[i].sh2;
			ba.nLen	  = STRUCT_SIZE_HELPER(SH2, sh2_eat_cycles);
			ba.szName = szText;
			BurnAcb(&ba);

			SCAN_VAR (Sh2Ext[i].suspend);

			SCAN_VAR (Sh2Ext[i].dreq);
			SCAN_VAR (Sh2Ext[i].dreq_pulse);
			SCAN_VAR (Sh2Ext[i].wdt_csr);
			SCAN_VAR (Sh2Ext[i].wdt_cnt);
			SCAN_VAR (Sh2Ext[i].wdt_base);
			SCAN_VAR (Sh2Ext[i].wdt_next);
			SCAN_VAR (Sh2Ext[i].wdt_ovf_unread);
			SCAN_VAR (Sh2Ext[i].frt_unread);
			SCAN_VAR (Sh2Ext[i].last_op);
			SCAN_VAR (Sh2Ext[i].sci_ssr);
			SCAN_VAR (Sh2Ext[i].sci_rdr);

#if FAST_OP_FETCH
			if (nAction & ACB_WRITE) {
				change_pc(sh2->pc & AM); // re-load the opbase
			}
#endif
		}

	}
	
	return 0;
}
