// Atari CAGE audio board (TMS320C31 @ 33.8688MHz, 4 channel DMA-driven DAC)

#ifndef CAGE_H
#define CAGE_H

// DSP instruction cycles per second
#define CAGE_CLOCK				(33868800 / 2)

#define CAGE_IRQ_DATA_READY		0x01
#define CAGE_IRQ_BUFFER_EMPTY	0x02

// boot_rom: 0x200000 bytes, main_rom: 0x1000000 bytes, both as little endian 32-bit words
// irq_cb: irq line to the main cpu, state is 0 or a mask of CAGE_IRQ_*
// speedup: address (in DSP ram) that is written in the idle loop, 0 for none
void cageInit(UINT8 *boot_rom, UINT8 *main_rom, void (*irq_cb)(INT32 state), UINT32 speedup);
void cageExit();
void cageReset();
INT32 cageScan(INT32 nAction, INT32 *pnMin);

// left and right gain for each of the 4 DAC channels
void cageSetRoute(INT32 channel, double left, double right);

// call at the start of the frame, with the number of cycles in the frame. the cycles run
// past the end of the previous frame are accounted for.
void cageNewFrame(INT32 cycles_per_frame);

// run the DSP up to this cycle of the frame
void cageRun(INT32 cycle);

// render one frame's worth of sound, at the end of the frame
void cageUpdate(INT16 *output, INT32 samples);

// main cpu interface. the DSP has to be synchronized to the main cpu first with cageRun()
void cage_reset_w(INT32 state);
UINT16 cage_main_r();
void cage_main_w(UINT16 data);
UINT16 cage_control_r();
void cage_control_w(UINT16 data);

#endif
