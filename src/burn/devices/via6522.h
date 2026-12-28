// MOS 6522 VIA (Versatile Interface Adapter)
// Based on MAME's 6522via.cpp
//
// Each VIA is clocked by a cpu: give via6522_init() that cpu's total-cycles callback,
// the VIA must run at the same clock as that cpu (the usual setup, phi2).
//
// Timers fire from via6522_update(), call it after each cpu slice.  For exact timer
// irqs, end each slice at via6522_next_event() and call via6522_update() after it,
// the "timer_changed" handler is called when a timer is (re)started so the driver can
// end the current slice (e.g. M6502RunEnd()).
//
// All timestamps are relative to the start of the frame: call via6522_new_frame()
// with the number of cycles the frame had, after the cpu has been run.
//
// Not emulated: the shift register shifts (SR reads and writes only store the value)
//               and T2's 8-bit mode while it clocks the shift register.

#define VIA6522_MAX			4

#define VIA6522_TIME_NEVER	0x7fffffffffffffffLL

struct via6522_interface
{
	UINT8 (*in_a)();				// port a input handler, NULL to use via6522_write_pa()
	UINT8 (*in_b)();				// port b input handler, NULL to use via6522_write_pb()
	void (*out_a)(UINT8 data);		// port a output
	void (*out_b)(UINT8 data);		// port b output
	void (*out_ca2)(INT32 state);
	void (*out_cb2)(INT32 state);
	void (*irq)(INT32 state);
	void (*timer_changed)();		// a timer was started, the next event may be sooner
};

void via6522_init(INT32 num, INT32 (*pCPUTotalCycles)(), const via6522_interface *intf);
void via6522_exit();
void via6522_reset(INT32 num);
void via6522_scan(INT32 nAction, INT32 *pnMin);

UINT8 via6522_read(INT32 num, INT32 offset);
void via6522_write(INT32 num, INT32 offset, UINT8 data);

// inputs
void via6522_write_pa(INT32 num, UINT8 data);
void via6522_write_pb(INT32 num, UINT8 data);		// a falling edge on pb6 clocks t2 in pulse counting mode
void via6522_set_pa_line(INT32 num, INT32 line, INT32 state);
void via6522_set_pb_line(INT32 num, INT32 line, INT32 state);
void via6522_write_ca1(INT32 num, INT32 state);
void via6522_write_ca2(INT32 num, INT32 state);
void via6522_write_cb1(INT32 num, INT32 state);
void via6522_write_cb2(INT32 num, INT32 state);

// timing
INT64 via6522_next_event(INT32 num);				// cycle of the next timer event, VIA6522_TIME_NEVER if none
void via6522_update(INT32 num);						// fire the timer events that are due
void via6522_new_frame(INT32 num, INT32 nCycles);	// rebase timestamps after a frame of nCycles

INT32 via6522_irq_state(INT32 num);
UINT8 via6522_read_pa(INT32 num);					// current port a / b output, no side effects
UINT8 via6522_read_pb(INT32 num);
