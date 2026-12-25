// Yamaha YMF292-F (SCSP)

// irq: the 68000's interrupt level and its state (CPU_IRQSTATUS_*)
// midi_out: a byte sent by the midi output
// total_cycles / cpu_clock: the cpu that accesses the chip, for the sync
void SCSPInit(INT32 clock, UINT8 *ram, INT32 ram_size, void (*irq)(INT32, INT32), void (*midi_out)(UINT8), INT32 (*total_cycles)(), INT32 cpu_clock);
void SCSPExit();
void SCSPReset();

// byte offsets, 16-bit registers; mem_mask as the 68000's (0xff00 even byte, 0x00ff odd byte)
UINT16 SCSPRead(UINT32 offset, UINT16 mem_mask);
void SCSPWrite(UINT32 offset, UINT16 data, UINT16 mem_mask);

void SCSPMidiIn(UINT8 data);

// the main cpu's interrupt line (mcipd & mcieb), optional
void SCSPSetMainIRQCallback(void (*main_irq)(INT32 state));
void SCSPSetExtsCallback(void (*exts)(INT16 *lr));	// external digital input (saturn: cd audio), one stereo sample per scsp sample

// runs the chip up to the cpu's position
void SCSPSync();
INT32 SCSPNextEvent();

// at the end of the frame: the frame's samples resampled into buffer (can be NULL), the next frame starts
void SCSPUpdate(INT16 *buffer, INT32 samples);

void SCSPSetRoute(double volume);
void SCSPScan(INT32 nAction, INT32 *pnMin);
