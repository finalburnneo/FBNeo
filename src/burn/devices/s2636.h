// Signetics 2636 Programmable Video Interface
// Based on MAME device by Vas Crabb

#define S2636_MAX_CHIPS				3

#define S2636_IS_PIXEL_DRAWN(p)		((p) & 0x08)
#define S2636_PIXEL_COLOR(p)		((p) & 0x07)

// width & height are the size of the visible area
void s2636_init(INT32 chip, INT32 width, INT32 height, INT32 y_offset, INT32 x_offset);
void s2636_exit();
void s2636_reset();
void s2636_scan(INT32 nAction, INT32 *pnMin);

// renders a whole frame (updates collision/completion flags too!)
// returned bitmap is width * height, 1 byte per pixel
// bits 0-2 are the color, bit 3 is set when the pixel is from an object or the score
UINT8 *s2636_update(INT32 chip);

// renders per-line, for games that change the registers mid-frame.
// call start_frame at the first visible line, then render_line for each line, in order.
void s2636_start_frame(INT32 chip);
UINT8 *s2636_render_line(INT32 chip, INT32 line);

UINT8 s2636_read(INT32 chip, UINT8 offset);
void s2636_write(INT32 chip, UINT8 offset, UINT8 data);
