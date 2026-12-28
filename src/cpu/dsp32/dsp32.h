// AT&T DSP32C
// Based on MAME core by Aaron Giles

#ifndef DSP32_H
#define DSP32_H

// output pins, passed to the callback
#define DSP32_OUTPUT_PIF	0x01
#define DSP32_OUTPUT_PDF	0x02

void Dsp32Init(void (*output_pins_cb)(UINT32));
void Dsp32Exit();
void Dsp32Reset();

// memory is little endian, start and end need to be multiples of 0x800
void Dsp32MapMemory(UINT8 *mem, UINT32 start, UINT32 end, INT32 type);

INT32 Dsp32Run(INT32 cycles); // in clocks, 4 for each instruction
INT32 Dsp32Idle(INT32 cycles);
INT32 Dsp32TotalCycles();
void Dsp32NewFrame();
void Dsp32RunEnd();
UINT32 Dsp32GetPC();

INT32 Dsp32Scan(INT32 nAction);

// host side of the parallel port
void Dsp32PioWrite(INT32 reg, INT32 data);
INT32 Dsp32PioRead(INT32 reg);

#endif
