// FinalBurn Neo - Sony PlayStation hardware core (R3000A + GTE + DMA + IRQ +
// root counters + GPU + MDEC + SPU + SIO0), as used by the PlayStation and by
// Namco System 10/11/12, ZN, etc.

#ifndef _PSX_INTF_H_
#define _PSX_INTF_H_

// Interrupt sources (I_STAT bits)
#define PSX_IRQ_VBLANK		0
#define PSX_IRQ_GPU			1
#define PSX_IRQ_CDROM		2
#define PSX_IRQ_DMA			3
#define PSX_IRQ_RCNT0		4
#define PSX_IRQ_RCNT1		5
#define PSX_IRQ_RCNT2		6
#define PSX_IRQ_SIO0		7
#define PSX_IRQ_SIO1		8
#define PSX_IRQ_SPU			9
#define PSX_IRQ_EXT			10

// GPU flavours
#define PSX_GPU_TYPE1		1		// CXD8514Q / CXD8538Q register layout
#define PSX_GPU_TYPE2		2		// CXD8561Q/CXD8654Q, 1MB or 2MB VRAM

// nRamSize: bytes of main RAM (power of two)
// pBios/nBiosSize: the ROM mapped at 0x1fc00000 (power of two, up to 4MB)
// nCpuHz: instruction rate (System 12 = 25000000, System 11 = 16934400)
// nGpuType: PSX_GPU_TYPE1 / PSX_GPU_TYPE2, nVramLines: 512 (1MB) or 1024 (2MB)
void   PsxInit(INT32 nRamSize, UINT8 *pBios, INT32 nBiosSize, INT32 nCpuHz, INT32 nGpuType, INT32 nVramLines);
void   PsxExit();
void   PsxReset();
INT32  PsxRun(INT32 nCycles);
void   PsxRunEnd();
INT32  PsxIdle(INT32 nCycles);
INT32  PsxTotalCycles();
void   PsxNewFrame();
INT32  PsxScan(INT32 nAction);
void   PsxOpen(INT32 nCpu);
void   PsxClose();
INT32  PsxGetActive();

// Frame timing used by GPUSTAT field/line bits and the hblank root counter
// Change the instruction rate (only straight before a PsxReset())
void   PsxSetCpuHz(INT32 nCpuHz);

void   PsxSetFrameTiming(INT32 nCyclesPerFrame, INT32 nLinesPerFrame);

// Signals from the board
void   PsxSetIRQ(INT32 nSource);			// latch an I_STAT bit (edge)
void   PsxVblank();							// vblank start: IRQ0 + GPU field toggle

// Access to everything outside the CPU's internal peripherals (expansion
// regions 0x1f000000-0x1f7fffff, 0x1f802000+, 0x1fa00000-0x1fbfffff, ...).
// Addresses passed are physical (0x1fxxxxxx); byte/half accesses get
// little-endian lane data.
void   PsxSetReadHandlers(UINT8 (*r8)(UINT32), UINT16 (*r16)(UINT32), UINT32 (*r32)(UINT32));
void   PsxSetWriteHandlers(void (*w8)(UINT32, UINT8), void (*w16)(UINT32, UINT16), void (*w32)(UINT32, UINT32));

// Fast read-only mapping of a physical region (must be 4KB aligned)
void   PsxMapReadOnly(UINT32 nStart, UINT32 nEnd, UINT8 *pMem);

// DMA channel device callbacks: called as fn(ram, byte_address, word_count)
void   PsxSetDmaReadCallback(INT32 nChannel, void (*fn)(UINT32 *, UINT32, INT32));
void   PsxSetDmaWriteCallback(INT32 nChannel, void (*fn)(UINT32 *, UINT32, INT32));

UINT32 PsxGetExpBase();
UINT8 *PsxGetRam();
UINT32 PsxGetRamSize();
UINT32 PsxGetPC();
void   PsxSetPC(UINT32 nPC);
UINT32 PsxGetGPR(INT32 nReg);
void   PsxSetGPR(INT32 nReg, UINT32 nVal);

// Patch a 32-bit word in the BIOS/ROM (for hacks); pBios is not copied
void   PsxWriteRomLong(UINT32 nAddress, UINT32 nData);

// x86 / x64 dynamic recompiler: on by default where supported (falls back to
// the interpreter when no executable memory is available); define PSX_NO_DRC
// to build without it. PsxGetDrc() reports whether it is active.
void   PsxSetDrc(INT32 nEnable);
INT32  PsxGetDrc();

// GPU output: PsxGpuGetDisplaySize() reports the current display mode size;
// PsxGpuDraw() renders the visible area into a pTransDraw-style buffer of
// xBGR555 values (use a 32768 entry palette). 24bpp modes are reduced to 555.
void   PsxGpuGetDisplaySize(INT32 *pnWidth, INT32 *pnHeight);
void   PsxGpuDraw(UINT16 *pDest, INT32 nWidth, INT32 nHeight);
// PsxGpuDrawDirect() writes the frame straight into a frontend buffer (nPitch
// bytes per line, nBpp 2/3/4); ctab is 96 entries: the output colour for each
// 5 bit level of red (0-31), green (32-63) and blue (64-95) alone, OR'd together.
void   PsxGpuDrawDirect(UINT8 *pDest, INT32 nPitch, INT32 nBpp, INT32 nWidth, INT32 nHeight, const UINT32 *ctab);

// The renderer draws on a second thread by default (output is identical);
// PsxGpuSetThreaded(0) draws straight away on the calling thread instead.
void   PsxGpuSetThreaded(INT32 enable);
INT32  PsxGpuGetThreaded();
INT32  PsxGpuDisplayEnabled();
INT32  PsxGpuIsPal();					// the video standard the GPU is set to (GP1 08h bit 3): 1 = PAL
// PsxGpuSetSnapLeft(1): show the picture from the left edge of the output,
// ignoring where the horizontal display range (GP1 06h) would put it (a game
// that starts its lines a little late then has no black border on the left).
// PsxGpuSetSnapLeft(2): only when it's as wide as the output, and up to 64 clocks
// (16 pixels at 640) to either side.
// Off by default (as the hardware); cleared by PsxInit().
void   PsxGpuSetSnapLeft(INT32 enable);
// PsxGpuSetLightgun(x, y): the light gun position the GPU latched (GP1 10h
// info 08h: x in video clocks, y in lines), until GP1 0Dh clears it
void   PsxGpuSetLightgun(INT32 x, INT32 y);

// Send part of the BIOS area (physical addresses, end exclusive) to the
// external handlers instead (System 10 EXIO board registers at 0x1fe00000).
void   PsxSetBiosOverlay(UINT32 nStart, UINT32 nEnd);

// SPU (24 voice ADPCM sound chip, 512KB sound RAM), for boards that use it
// (System 10, ZN): call PsxSpuInit() after PsxInit(); reset, save states and
// exit then come with the CPU's. PsxSpuUpdate() renders the frame's sound
// (stereo, nLen samples at nBurnSoundRate) - call it once at the end of each
// frame, before the next PsxNewFrame(), even when pOut is NULL.
// nSpuClock: the SPU's clock (a PlayStation's is 33868800, a sample every 768 clocks)
void   PsxSpuInit(INT32 nSpuClock = 33868800);
void   PsxSpuExit();
void   PsxSpuReset();
void   PsxSpuScan(INT32 nAction);
void   PsxSpuUpdate(INT16 *pOut, INT32 nLen);

// SPU CD audio input (PlayStation consoles): fn is called once per SPU sample
// (44100Hz) for the CD's left / right output, before the CD volume
// (0x1f801db0) and the SPUCNT CD enable are applied.
void   PsxSpuSetCdAudioCallback(void (*fn)(INT32 *pnLeft, INT32 *pnRight));

// SIO0 (pad / memory card port) devices: xfer() gets each byte sent while a
// port (0/1) is selected and returns the byte that comes back, setting *ack
// when the device acknowledges (asks for the next byte); select() follows the
// port's select line.
void   PsxSetSio0Handlers(UINT8 (*xfer)(INT32 nPort, UINT8 nData, INT32 *pnAck), void (*select)(INT32 nPort, INT32 bSelected));
// ZN: every byte goes to xfer(), whether the port's select is on or not (the
// board's devices have their own selects); *pnAck > 1 gives the ticks from the
// end of the byte to the /ACK pulse. PsxSio0Ack() sends an /ACK pulse after
// nDelay 33.8688MHz ticks (when nothing is under way). Both cleared by PsxInit().
void   PsxSetSio0Raw(INT32 nEnable);
void   PsxSio0Ack(INT64 nDelay);

// CD-ROM controller registers (0x1f801800 - 0x1f801803, byte wide)
// linked-list GPU DMA sent as the GPU draws it, not all at once: on by default,
// PsxSetGpuDmaPaced(0) (after PsxInit) sends whole lists at once
void   PsxSetGpuDmaPaced(INT32 nEnable);
// PsxSetGpuConsoleFillRate(1) (after PsxInit): the GPU fill rates of the console
void   PsxSetGpuConsoleFillRate(INT32 nEnable);
// PsxSetSpuDmaTime(n) (after PsxInit): SPU write DMAs (channel 4) end n
// 33.8688MHz ticks after they start. todo: figure out correct timing based on n_transfers
void   PsxSetSpuDmaTime(UINT32 nTicks);
// PsxSetIrqOffLoop(start, end) (after PsxInit): an interrupt while the cpu is
// at start - end (inclusive) turns them all off instead
void   PsxSetIrqOffLoop(UINT32 nStart, UINT32 nEnd);
// paced GPU DMA: pCb(ram32, addr, size) sees each packet (ram32[addr >> 2],
// header excluded) just before the GPU takes it, and may change it in RAM
// (game-specific fixes); cleared by PsxInit()
void   PsxSetGpuDmaPacketHook(void (*pCb)(UINT32 *ram32, UINT32 addr, INT32 size));
void   PsxSetCdromHandlers(UINT8 (*r8)(INT32 nReg), void (*w8)(INT32 nReg, UINT8 nData));

// One timer for board devices: fn is called once the given number of
// 33.8688MHz ticks have passed (from inside PsxRun(), so it may raise IRQs);
// a negative count cancels it. The timer is part of the CPU's save state.
void   PsxSetDeviceEventCallback(void (*fn)());
void   PsxScheduleDeviceEvent(INT64 nTicks);
UINT64 PsxGetTicks();					// current time, in 33.8688MHz ticks

// Cheat / debugger glue
UINT8  PsxCheatRead(UINT32 a);
void   PsxCheatWrite(UINT32 a, UINT8 d);

extern struct cpu_core_config PsxConfig;

#endif
