#include <stdint.h>

#ifndef FASTCALL
 #undef __fastcall
 #define __fastcall
#endif

typedef unsigned char (__fastcall *pSh2ReadByteHandler)(unsigned int a);
typedef void (__fastcall *pSh2WriteByteHandler)(unsigned int a, unsigned char d);
typedef unsigned short (__fastcall *pSh2ReadWordHandler)(unsigned int a);
typedef void (__fastcall *pSh2WriteWordHandler)(unsigned int a, unsigned short d);
typedef unsigned int (__fastcall *pSh2ReadLongHandler)(unsigned int a);
typedef void (__fastcall *pSh2WriteLongHandler)(unsigned int a, unsigned int d);

extern int has_sh2;

void __fastcall Sh2WriteByte(unsigned int a, unsigned char d);
unsigned char __fastcall Sh2ReadByte(unsigned int a);

int Sh2Init(int nCount);
void Sh2Exit();

void Sh2Open(const int i);
void Sh2Close();
int Sh2GetActive();

void Sh2Reset();
void Sh2Reset(unsigned int pc, unsigned r15); // hack
int Sh2Run(int cycles);

int Sh2MapMemory(unsigned char* pMemory, unsigned int nStart, unsigned int nEnd, int nType);
int Sh2MapHandler(uintptr_t nHandler, unsigned int nStart, unsigned int nEnd, int nType);

int Sh2SetReadByteHandler(int i, pSh2ReadByteHandler pHandler);
int Sh2SetWriteByteHandler(int i, pSh2WriteByteHandler pHandler);
int Sh2SetReadWordHandler(int i, pSh2ReadWordHandler pHandler);
int Sh2SetWriteWordHandler(int i, pSh2WriteWordHandler pHandler);
int Sh2SetReadLongHandler(int i, pSh2ReadLongHandler pHandler);
int Sh2SetWriteLongHandler(int i, pSh2WriteLongHandler pHandler);

void Sh2SetIRQLine(const int line, const int state); // line = irl level 1-15, 16 = nmi (CPU_IRQSTATUS_HOLD)

unsigned int Sh2GetPC(int n);
void Sh2StopRun();
void Sh2SetVBR(unsigned int i);
void Sh2SetGBR(unsigned int i);

// external dma requests (DREQ0/1), for channels set to external request (CHCR.AR = 0)
void Sh2SetDreq(int i, int channel, int state); // level
void Sh2PulseDreq(int i, int channel);          // single transfer

// free-running timer input capture pin (FTI), e.g. saturn MINIT/SINIT
void Sh2SetFTI(int i, int state); // level, captures on the edge selected by TCR.IEDG
void Sh2PulseFTI(int i);          // one capture

// on-chip cache emulation for cpu i (off by default); maps the cache data array at 0xc0000000
void Sh2SetCacheEmulation(int i, int enable);
// with the cache emulation: opcodes always come from the MAP_FETCH memory, for the boards that decrypt them (cps3)
void Sh2SetCacheOpcodeMap(int i, int enable);
// turns all the timings set above and below off or on, at any time. the savestates keep the same size
void Sh2SetTimings(int i, int enable);

// bus wait states for cpu i, in cpu cycles per 64 kbyte page (off until the first call):
// read = read or first longword of a cache fill, burst = following fill longwords, write = write buffer busy time
void Sh2SetWaitStates(int i, unsigned int nStart, unsigned int nEnd, int read, int burst, int write);
// after Sh2SetWaitStates: bus occupation of a single read when longer than its latency (0 = same),
// and bus cycles kept after a write before the next access (synchronous dram precharge)
void Sh2SetBusOccupation(int i, unsigned int nStart, unsigned int nEnd, int read_busy, int write_recovery);
// after Sh2SetWaitStates: a 16-bit bus, the wait states counting per 16-bit access: split bit 0, a longword
// read takes two (and a cache line eight), bit 1, a longword write takes two
void Sh2SetBusSplit(int i, unsigned int nStart, unsigned int nEnd, int split);
void Sh2SetSplitWrite(int i, unsigned int nStart, unsigned int nEnd, int first);
// after Sh2SetWaitStates: whole cache line fill when it isn't read + the burst accesses (0 = it is),
// and bus cycles kept after a write when the next access is a read
void Sh2SetBusTurnaround(int i, unsigned int nStart, unsigned int nEnd, int fill, int write_to_read);

// called before each cpu access that reaches the bus (wait states on), with its address, the cycle it starts at
// (Sh2TotalCycles time of the running cpu) and the cycles it keeps the bus; returns extra wait cycles
void Sh2SetBusArbiter(int (*cb)(unsigned int a, unsigned int start, int busy));

// pipeline timing for cpu i (off by default): load-use and multiplier stalls, interrupt acceptance cycles
void Sh2SetPipelineTiming(int i, int enable);

// slave mode (MD5 pin), read back in BCR1.MASTER
void Sh2SetSlaveMode(int i, int slave);

// external interrupt vector, used when ICR.VECMD is set: returns the vector of the interrupt at
// that level. Sh2SetIRQLine can be called from it (taken into account after the exception starts)
void Sh2SetIRQVectorCallback(int i, int (*cb)(int line));

// 1: wires the serial interfaces of cpu 0 and 1 together (32x), 2: they work with nothing connected,
// 0: plain registers
void Sh2SetSciLink(int link);

void Sh2BurnUntilInt(int);
int Sh2SkipLoop(int period, int end); // whole turns of an idle loop

INT32 Sh2TotalCycles();
void Sh2NewFrame();
void Sh2BurnCycles(int cycles);
void Sh2Idle(int cycles);
void Sh2SetEatCycles(int i);

int Sh2Scan(int);


void Sh2CheatWriteByte(UINT32 a, UINT8 d); // cheat core
UINT8 Sh2CheatReadByte(UINT32 a);

extern struct cpu_core_config Sh2Config;

// depreciate this and use BurnTimerAttach directly!
#define BurnTimerAttachSh2(clock)	\
	BurnTimerAttach(&Sh2Config, clock)
