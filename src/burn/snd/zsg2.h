// ZOOM ZSG-2 wavetable synthesizer

#ifndef _ZSG2_H_
#define _ZSG2_H_

void zsg2_init(UINT8 *rom, INT32 len);	// rom: little endian 32 bit words
void zsg2_exit();
void zsg2_reset();
void zsg2_sample(INT32 *out);			// one sample of the 4 outputs
void zsg2_write(INT32 offset, UINT16 data);	// offset: 16 bit word (0x000 - 0x3ff)
UINT16 zsg2_read(INT32 offset);
void zsg2_scan(INT32 nAction);

#endif
