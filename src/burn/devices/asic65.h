// Atari ASIC65 math coprocessor

#define ASIC65_ROMBASED		-1	// run the TMS320C15 program
#define ASIC65_STANDARD		0	// simulations, for undumped internal roms
#define ASIC65_STEELTAL		1
#define ASIC65_GUARDIANS	2

// rom (0x2000 bytes) is only used by ASIC65_ROMBASED
// cpu_clock is the clock of the 68k that is connected to the chip
void asic65Init(INT32 type, UINT8 *rom, INT32 cpu_clock);
void asic65Exit();
void asic65Reset();
INT32 asic65Scan(INT32 nAction, INT32 *pnMin);

// the 68k needs to be open for all of these
void asic65NewFrame();
void asic65EndFrame(INT32 cpu_cycles); // 68k cycles in this frame

void asic65_reset_line(INT32 state);
void asic65_data_w(INT32 offset, UINT16 data);
UINT16 asic65_read();
UINT16 asic65_io_r();
