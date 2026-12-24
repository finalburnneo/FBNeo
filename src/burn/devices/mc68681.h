// MC68681 / SCN2681 DUART
// Based on MAME's mc68681.cpp
//
// The counter/timer runs from the host cpu's cycle count: call mc68681_update() after
// each slice of the host cpu.  Register reads and writes catch up on their own.
//
// Timestamps are relative to the start of the frame: call mc68681_new_frame() with the
// number of host cycles the frame had, after the host cpu has been run.
//
// Transmitted bytes are sent right away, the baud rate is only used when it clocks the counter.

#define MC68681_MAX			2

void mc68681_init(INT32 num, INT32 nClock, INT32 nHostClock, INT32 (*pHostTotalCycles)(), void (*irq)(INT32 state));
void mc68681_exit();
void mc68681_reset(INT32 num);
void mc68681_scan(INT32 nAction, INT32 *pnMin);

void mc68681_set_tx_callback(INT32 num, void (*tx)(INT32 channel, UINT8 data));
void mc68681_set_output_callback(INT32 num, void (*out)(UINT8 data));

UINT8 mc68681_read(INT32 num, INT32 offset);
void mc68681_write(INT32 num, INT32 offset, UINT8 data);
UINT8 mc68681_get_irq_vector(INT32 num);

// inputs
void mc68681_receive(INT32 num, INT32 channel, UINT8 data);
void mc68681_set_input_port(INT32 num, UINT8 data);

// timing
void mc68681_update(INT32 num);
void mc68681_new_frame(INT32 num, INT32 nCycles);
