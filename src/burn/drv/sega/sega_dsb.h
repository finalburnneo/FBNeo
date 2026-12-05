// Sega digital sound boards (z80 or 68000 + mpeg decoder), linked to the host by usart 2 of model1_snd

#ifndef SEGA_DSB_H
#define SEGA_DSB_H

#define DSB_CLOCK	4000000
#define DSB2_CLOCK	8000000

// rom: 0x8000 bytes of z80 code, ram: 0x8000 bytes, mpeg: the mpeg data
void DsbInit(INT32 nCpu, UINT8 *rom, UINT8 *ram, UINT8 *mpeg);
void DsbExit();
void DsbReset();	// the z80 is reset by the driver
void DsbIRQUpdate();	// with the z80 open
void DsbSetRoute(double nVolume);	// after DsbInit / Dsb2Init
void DsbRender(INT16 *out, INT32 len);	// once per frame, even without sound output
void DsbScan(INT32 nAction);

// DSB2: 68000 nCpu, rom: 0x20000 bytes, ram: 0x20000 bytes; Exit, Reset (the 68000 is reset by the driver), Render and Scan are shared
void Dsb2Init(INT32 nCpu, UINT8 *rom, UINT8 *ram, UINT8 *mpeg);
void Dsb2Run(INT32 nCycles);	// with the 68000 open

#endif
