// National Semiconductor COP420 4-bit microcontroller

// rom - 0x400 bytes
// the clock is divided by 16 (or 4, 8, 32, a mask option) for the instruction cycles, all cycles here are instruction cycles
void cop420Init(UINT8 *rom);
void cop420Exit();
void cop420Reset();
INT32 cop420Run(INT32 cycles);
INT32 cop420Idle(INT32 cycles);
INT32 cop420TotalCycles();
void cop420NewFrame();
void cop420RunEnd();
void cop420Scan(INT32 nAction);

// ports: L is 8 bits, D, G and IN are 4 bits, SI, SO, SK and CKO are 1 bit
void cop420SetReadL(UINT8 (*handler)());
void cop420SetReadG(UINT8 (*handler)());
void cop420SetReadIN(UINT8 (*handler)());
void cop420SetReadSI(UINT8 (*handler)());
void cop420SetReadCKO(UINT8 (*handler)());
void cop420SetWriteL(void (*handler)(UINT8)); // 0xff when the port is not driven
void cop420SetWriteG(void (*handler)(UINT8));
void cop420SetWriteD(void (*handler)(UINT8));
void cop420SetWriteSO(void (*handler)(UINT8));
void cop420SetWriteSK(void (*handler)(UINT8));
