// Entertainment Sciences Real-Time Image Processor (RIP)

// prom - 7 x 0x200 bytes of microcode, most significant byte first
// lbrm_prom - vertical scaling prom, 0x200 bytes
// fdt_r / fdt_w - figure data table, 16 bit
// draw - draws one line of a figure to the line buffer, returns the number of cycles it takes
void esripInit(UINT8 *prom, UINT8 *lbrm_prom, UINT16 (*fdt_r)(UINT16), void (*fdt_w)(UINT16, UINT16), INT32 (*draw)(INT32 l, INT32 r, INT32 fig, INT32 attr, INT32 addr, INT32 col, INT32 x_scale, INT32 bank));
void esripExit();
void esripReset();
void esripSetRESETLine(INT32 state);
void esripScan(INT32 nAction);

INT32 esripRun(INT32 cycles);
INT32 esripIdle(INT32 cycles);
INT32 esripTotalCycles();
void esripNewFrame();
void esripRunEnd();

void esrip_set_status(UINT8 data);	// status inputs
void esrip_set_hblank(INT32 state);
UINT8 esrip_get_status();			// status outputs
