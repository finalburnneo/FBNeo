// FinalBurn Neo Sega Model 2 driver module
// Based on MAME's model2 driver (R. Belmont, Olivier Galibert, ElSemi, Angelo Salese)
//
// Different from MAME (2026-12-03) :
// - SCSP timers: each timer is an 8-bit counter loaded on the next prescaler boundary, and the 68000 runs up to each timer event. The period now matches a real Sega Rally cabinet (51 samples for timer A).
// - SHARC float maths: each result is rounded once, to nearest even or toward zero depending on MODE1 TRUNCATE. The multiplier flushes denormals, and overflow gives the largest finite value under TRUNCATE.
// - i960: float to integer conversions round halfway values to even and clamp out-of-range values, as the 80960KB manuals describe.
// - 3D frame buffers: double buffering as on the real board. A display list is built at vblank, rasterized during the next frame, then the frame buffers swap, so the screen shows the list from two frames before.
// - 2D layer priority: the first tilemap category now hides the second one where it is drawn. This fixes the Virtua Cop 2 stage select icons and the Zero Gunner ranking screen.
// - Tilemaps: drawn line by line as the beam reaches them, so changes made outside vblank show up (e.g. Gunblade NY credit text).
// - Link board: emulated as a ring of one cabinet, so games set up as linked (their default) boot.
// - Copro sync: the TGP and SHARC run lazily behind the i960 and are caught up when the i960 waits on their FIFOs.

#include "tiles_generic.h"
#include "i960_intf.h"
#include "mb86233_intf.h"
#include "sharc_intf.h"
#include "mb86235_intf.h"
#include "sega_dsb.h"
#include "m68000_intf.h"
#include "z80_intf.h"
#include "burn_ym2612.h"
#include "multipcm.h"
#include "eeprom.h"
#include "model1_snd.h"
#include "model1_io.h"
#include "sega_315_5292.h"
#include "sega_315_5881.h"
#include "scsp.h"
#include "burn_gun.h"
#define THREADY_NO_GLOBAL
#include "thready.h"
#include <math.h>
#include <float.h>

// -----------------------------------------------------------------------------
// Variables and constants

static UINT8 *AllMem;
static UINT8 *MemEnd;
static UINT8 *AllRam;
static UINT8 *RamEnd;

static UINT8 *DrvMainROM;       // i960 program, 0x000000-0x1fffff
static UINT8 *DrvDataROM;       // main data, 0x02000000-0x03ffffff
static UINT32 *DrvCoproData;    // tgp data roms (collision, height maps)
static UINT32 *DrvPolyROM;      // models
static UINT16 *DrvTexROM;       // textures
static UINT32 *DrvTgpTables;    // sin/cos, atan, 1/x, 1/sqrt(x)
static UINT8 *DrvSndROM;
static UINT8 *DrvPCMROM[2];
static UINT8 *DrvDriveROM;
static UINT8 *DrvIOROM;
static UINT8 *DrvScspROM;       // model 2a: scsp sound board
static UINT8 *DrvScspSamples;
static UINT8 *DrvScspRAM;

static UINT8 *DrvWorkRAM;       // 0x00500000
static UINT8 *DrvMainRAM2;      // 0x00200000 (original model 2)
static UINT32 *DrvBufferRAM;    // 0x00900000, the geometrizer's input
static UINT8 *DrvCtrlRAM;       // 0x00e00000, cpu control (wait states)
static UINT8 *DrvTileRAM;       // 0x01000000
static UINT8 *DrvCharRAM;       // 0x01080000
static UINT16 *DrvPalRAM;       // 0x01800000
static UINT16 *DrvColorXlat;    // 0x01810000
static UINT8 *DrvBackupRAM;     // 0x01d00000
static UINT8 *DrvDPRAM;         // 0x01c00000, shared with the i/o board
static UINT8 *DrvCommRAM;       // 0x01a00000, the link board's shared memory
static UINT32 *DrvTexRAM[2];    // 0x12000000 / 0x12400000
static UINT8 *DrvLumaRAM;       // 0x12800000
static UINT16 *DrvFbRAM;        // 0x11600000, the two 512x512 frame buffers (last bronx only)
static UINT32 *DrvTgpProgram;   // uploaded by the i960
static UINT64 *DrvTgpx4Program;
static UINT8 *DrvSndRAM;
static UINT8 *DrvIORAM;

static UINT8 DrvRecalc;

// board state
static UINT32 intreq;
static UINT32 intena;
static UINT32 intena_pending;	// written, takes effect 2 cycles later (not saved: always within a run)
static UINT32 timer_val[4];
static UINT32 timer_orig[4];
static INT32 timer_start[4];    // i960 cycle the timer was started at
static UINT8 timer_run[4];
static UINT32 coproctl;
static UINT32 coprocnt;
static UINT32 geoctl;
static UINT32 geocnt;
static UINT32 geo_write_start;
static UINT32 geo_read_start;
static UINT32 videocontrol;
static UINT8 render_mode;
static UINT8 render_test_mode;
static UINT8 render_unk;
static UINT32 frame_number;
static UINT8 ctrlmode;
static INT32 board_2a;          // 2a-crx: scsp sound, 315-5649 i/o
static INT32 board_2b;          // 2b-crx: as the 2a, with a sharc (adsp-21062) as the copro
static INT32 board_2c;          // 2c-crx: as the 2b, with a tgpx4 (mb86235) as the copro
#define BOARD_2BC   (board_2b || board_2c)
static INT32 analog_game;       // a drive board (force feedback)
static INT32 io_board2;         // model1io2 i/o board (virtua cop)
static UINT8 rchase2_cmd;       // also ski super g's drive board command
static INT32 ski_board;         // ski super g: the drive board answers on port d
static INT32 airwlkrs_game;     // air walkers: 4 players, the pair read is selected by port f bit 7
static UINT8 key_matrix;
static INT32 rchase2_seat;
static INT32 samples_mirror;    // the sample roms repeat at 4MB
static INT32 gun_game;          // lightguns: 1 virtua cop, 2 virtua cop 2, 3 gunblade ny, 4 rail chase 2 (mounted, analog), 5 house of the dead
#define GUN_ANALOG  (gun_game == 3 || gun_game == 4)
static INT32 gun_bel;           // behind enemy lines: gunblade's guns, no sights on screen to match
static INT32 gun_pots_full;     // rail chase 2 (older): the guns' pots span 00-ff
static INT32 data_mirror;       // 1: after a short last data rom pair, its last 1MB repeats up to 16MB, 2: every unloaded 1MB repeats the one below
static INT32 tex_size = 0x1000000;  // texture rom region, mirrored
static INT32 tex_fill;
static INT32 tex_size_hi;       // the upper half's own mirror size
static INT32 poly_mirror;       // the last polygon rom pair repeats up to the region's size
static INT32 poly_size;         // polygon rom region
static UINT32 poly_mask;
static INT32 m1snd_2a;          // 2a with a second, model 1 sound board (manx tt dx)
static INT32 has_dsb;           // a digital sound board on the main usart: 1 z80 (DSB), 2 68000 (DSB2)
static UINT8 *DrvDSBROM;
static UINT8 *DrvDSBMPEG;
static UINT8 *DrvDSBRAM;
static INT16 *m1snd_buffer = NULL;
static INT32 motion_board;      // 1 manx tt: the motion slider, 2 motor raid dx: the drive board
static INT32 motion_cmds;
static INT32 analog_layout;
#define AN_DAYTONA      1
#define AN_SRALLY       2
#define AN_DESERT       3
#define AN_BIKE         4
#define AN_SKYTARGET    5
#define AN_DYNABB       6
#define AN_INDY500      7
#define AN_SGT24H       8
#define AN_TOPSKATR     9
#define AN_WAVERUNR     10
#define AN_SKISUPRG     11
#define AN_SEGAWSKI     12
#define AN_POWSLED      13
static UINT8 eeprom_default[0x80];
static INT32 has_eeprom_default;
static const UINT8 *eeprom_settings;    // set up eeprom (read order) for a blank one

// behind enemy lines: its settings once the guns are calibrated in its test mode, the guns being
// unusable until then: x 0x69-0xff (gun 2: 0x00-0x96), y 0x11-0xae, bottom left to top right
static const UINT8 bel_eeprom[0x80] = {
    0x2f, 0xe6, 0x00, 0x01, 0x4d, 0x4c, 0x21, 0x43, 0x00, 0x00, 0x01, 0x00, 0x01, 0x01, 0x01, 0x00,
    0xff, 0x01, 0x01, 0xff, 0x01, 0x01, 0x69, 0x00, 0x11, 0x00, 0x96, 0x11, 0x9d, 0x96, 0xff, 0x9d,
    0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x00, 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0x2f, 0xe6, 0x00, 0x01, 0x4d, 0x4c, 0x21, 0x43, 0x00, 0x00, 0x01, 0x00, 0x01, 0x01, 0x01, 0x00,
    0xff, 0x01, 0x01, 0xff, 0x01, 0x01, 0x69, 0x00, 0x11, 0x00, 0x96, 0x11, 0x9d, 0x96, 0xff, 0x9d,
    0x05, 0x05, 0x05, 0x05, 0x05, 0x05, 0x00, 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff
};

// daytona hacks: to the maxx's pic at 0x240000, gtx's banked rom over the data at 0x2c00000
static INT32 maxx_prot;
static UINT8 maxx_state;
static INT32 gtx_prot;
static INT32 powsled_main;
static UINT8 gtx_state;
static UINT8 *DrvGtxROM = NULL;
static UINT8 gun_mux;           // 315-5649 serial channel 2 (virtua cop 2)
static UINT16 gun_values[4];    // p1 y, p1 x, p2 y, p2 x
static UINT8 gun_offscreen;
#define GUN_EDGE    4       // native pixels
static UINT8 io_port[7];        // 315-5649
static UINT8 io_config;
static UINT8 io_mode;
static UINT8 io_analog;
static UINT8 scsp_bank;
static INT32 usart_ticks_done;
static UINT8 gear_sel;
static UINT8 gear_prev;
static UINT32 vblank_count;

// link board, as a ring of one cabinet (its frames come back to itself)
#define COMM_QUEUE      4
#define COMM_FRAME_MAX  0x1000

struct comm_frame {
    INT32 len;
    UINT8 data[COMM_FRAME_MAX + 1];
};

static UINT8 comm_cn;
static UINT8 comm_fg;
static UINT8 comm_zfg;
static UINT8 comm_enable;
static UINT8 comm_alive;
static UINT8 comm_timer;
static UINT8 comm_id;
static UINT8 comm_count;
static UINT8 comm_zfg_delay;
static INT32 comm_q_rd;
static INT32 comm_q_count;
static comm_frame comm_queue[COMM_QUEUE];
static comm_frame comm_buf;

// copro (tgp or sharc)
#define FIFO_SIZE   (board_2b ? 16 : 8)
#define FIFO_BUF    64
#define SHARC_RATIO_NUM 32      // sharc (32MHz) against the i960 (25MHz)
#define SHARC_RATIO_DEN 25
#define TGPX4_RATIO_NUM 4       // tgpx4 (20MHz) against the i960 (25MHz)
#define TGPX4_RATIO_DEN 5

struct copro_fifo {
    UINT32 data[FIFO_BUF];
    INT32 rd;
    INT32 count;
};

static copro_fifo fifo_in;      // i960 -> tgp
static copro_fifo fifo_out;     // tgp -> i960
static UINT8 tgp_wait_in;
static UINT8 tgp_wait_out;
static UINT8 tgp_halted;
static INT32 tgp_lead;
static UINT32 tgp_bank;
static UINT32 tgp_sincos_base;
static UINT32 tgp_inv_base;
static UINT32 tgp_isqrt_base;
static UINT32 tgp_atan_base[4];

static UINT8 DrvReset;
static UINT8 DrvJoy1[8];
static UINT8 DrvJoy2[8];
static UINT8 DrvJoy3[8];
static UINT8 DrvJoy4[8];
static UINT8 DrvJoy5[8];
static UINT8 DrvJoy6[8];
static UINT8 DrvDips[4];
static UINT8 DrvInputs[5];
static INT16 DrvAnalogPort0;
static INT16 DrvAnalogPort1;
static INT16 DrvAnalogPort2;
static INT16 DrvAnalogPort3;
static INT16 DrvGun[4];
static UINT8 analog_values[8];

#define I960_CLOCK      25000000
#define TGP_RATIO_NUM   2       // tgp (50MHz / 3) against the i960 (25MHz)
#define TGP_RATIO_DEN   3
#define HTOTAL          656
#define VTOTAL          424
#define SCREEN_W        496
#define SCREEN_H        384
#define VBLANK_LINE     384
#define REFRESH_RATE    (16000000.0 / (HTOTAL * VTOTAL))
#define I960_CYCLES_FRAME   ((INT32)(I960_CLOCK / REFRESH_RATE))
#define USART_DIV       50      // 500KHz from the i960 clock
#define SCSP_CLOCK      22579200
#define SCSP_CPU_CLOCK  11289600

// fake dips, read at start (see DrvInit)
#define RESOLUTION_DIPS(dipval) \
    {0     , 0xfd, 0   , 5   , "Resolution"         }, \
    {dipval, 0x01, 0x07, 0x00, "Original"           }, \
    {dipval, 0x01, 0x07, 0x01, "720p"               }, \
    {dipval, 0x01, 0x07, 0x02, "1080p"              }, \
    {dipval, 0x01, 0x07, 0x03, "1440p"              }, \
    {dipval, 0x01, 0x07, 0x04, "2160p"              }, \
    {0     , 0xfd, 0   , 2   , "Hi-res 2D scaling"  }, \
    {dipval, 0x82, 0x08, 0x00, "Sharp (filtered)"   }, \
    {dipval, 0x00, 0x07, 0x00, NULL                 }, \
    {dipval, 0x82, 0x08, 0x08, "Nearest"            }, \
    {dipval, 0x00, 0x07, 0x00, NULL                 },

static void tile_flush();

// coprocessor (TGP) and its fifos
static inline INT32 fifo_empty(copro_fifo *f) { return f->count == 0; }

static inline INT32 copro_ratio_num() { return board_2b ? SHARC_RATIO_NUM : board_2c ? TGPX4_RATIO_NUM : TGP_RATIO_NUM; }
static inline INT32 copro_ratio_den() { return board_2b ? SHARC_RATIO_DEN : board_2c ? TGPX4_RATIO_DEN : TGP_RATIO_DEN; }
static inline INT32 copro_total_cycles() { return board_2b ? sharcTotalCycles() : board_2c ? mb86235TotalCycles() : mb86233TotalCycles(); }
static inline void copro_run(INT32 cycles) { if (board_2b) sharcRun(cycles); else if (board_2c) mb86235Run(cycles); else mb86233Run(cycles); }
static inline void copro_idle(INT32 cycles) { if (board_2b) sharcIdle(cycles); else if (board_2c) mb86235Idle(cycles); else mb86233Idle(cycles); }
static inline void copro_run_end() { if (board_2b) sharcRunEnd(); else if (board_2c) mb86235RunEnd(); else mb86233RunEnd(); }

// the tgp and the tgpx4 stall on the fifos
static inline void tgp_stall() { if (board_2c) mb86235Stall(); else mb86233Stall(); }
static inline void tgp_set_halt(INT32 state) { if (board_2c) mb86235SetHalt(state); else mb86233SetHalt(state); }

// the i960 waits on the tgp: run the tgp in small steps, the i960 spends that time
static INT32 tgp_i960_waiting;  // 1: the i960 waits for tgp output, 2: for room in the input fifo

// palette
static UINT8 gamma_table[256];

// 3d: geometrizer (hle, its program is internal on the original board), z-sort and rasterizer
#define MAX_POLYGONS    32768

struct m2_vert {
    float x, y;
    float p[3];     // z, u, v
};

struct m2_plane {
    m2_vert normal;
    float distance;
};

struct m2_texparam {
    float diffuse;
    float ambient;
    UINT32 specular_control;
    float specular_scale;
};

struct m2_poly {
    m2_poly *next;
    m2_vert v[8];
    UINT8 num_vertices;
    UINT16 z;
    UINT16 texheader[4];
    UINT8 luma;
    INT32 texlod;
    INT16 viewport[4];
    INT16 center[2];
    UINT8 window;
    float ymin, ymax;   // screen rows, before the crtc offset
};

// rasterizer registers, kept across frames
struct m2_raster {
    INT16 viewport[4];
    INT16 center[4][2];
    UINT16 center_sel;
    UINT32 reverse;
    INT32 z_adjust;
    float polygon_z;
    UINT8 master_z_clip;    // latched from the register at the list start
    UINT32 cur_command;
    UINT32 command_buffer[32];
    UINT32 command_index;
    UINT8 cur_window;
    m2_plane clip_plane[4][4];
};

struct m2_geo {
    UINT32 mode;
    float matrix[12];
    float matrix2[12];  // top skater: the second matrix (command 1b)
    m2_vert focus;
    m2_vert light;
    float lod;
    float coef_table[32];
    m2_texparam texture_parameters[32];
};

// last bronx: the geometrizer's environment mapping (commands 1a-1c), uv pairs built from the
// transformed object coordinates, then sent as texture point data
struct m2_geo_mesh {
    UINT32 begin;
    UINT32 current;
    UINT32 texture_start;
    UINT32 texture_begin;
    UINT32 texture_next;
    UINT32 texture_end;
    UINT32 mode;
    UINT32 uv[0x8000];
};

static m2_raster raster;
static m2_geo geo;
static INT32 geo_mesh;          // last bronx's geometrizer program
static INT32 has_fb;            // the i960 draws in the frame buffers (render test mode)
static INT32 geo_compact;       // top skater's geometrizer program
static INT32 geo_compact_now;   // in a compact object data command (11)
static m2_geo_mesh *mesh;
static UINT16 *RasterTexRAM;    // texture point / header ram (0x10000 words)
static UINT8 *RasterLogRAM;     // 0x8000
static UINT32 *PolyRAM0;        // slow polygon ram
static UINT32 *PolyRAM1;        // fast polygon ram

static UINT8 master_z_clip;     // 0xff disables the z clip

// the geometrizer's state before each of the last three lists, with their display lists: the
// state saves the ones before the last list and before the oldest, the others are rebuilt from
// them after a load
struct geo_snap {
    UINT16 *tex;
    UINT8 *log;
    UINT32 *poly0;
    UINT32 *poly1;
    m2_geo_mesh *mesh;
    m2_raster raster;
    m2_geo geo;
    UINT32 *buffer;
    UINT32 read_start;
    UINT8 z_clip;
    INT32 ok;       // the state before the list is there
    INT32 buf_ok;   // the display list is there
};

static geo_snap snaps[4];       // 3: work copy
static UINT8 *GeoPool;
static m2_geo_mesh *MeshPool;
static INT32 snap_cur;          // the last list's, the oldest's is snap_cur + 1
static INT32 snap_count;        // lists since the reset, up to 3
static UINT32 snap_dirty[3];    // rams written by the last list, the one before, the oldest
static UINT32 geo_dirty;
static INT32 live_lost;         // the live state is to rebuild (state load)
static UINT8 snap_saved;        // the state holds the oldest (1) and middle (2) lists' data

// the polygon lists, built at vblank from the display lists. the screen shows the list of two
// frames before: the rasterizer draws a list in the next frame, then the frame buffers swap
struct m2_list {
    m2_poly *polys;
    m2_poly **sorted;
    m2_poly **order;    // drawing order: later windows first, front to back in each
    UINT32 count;
    UINT16 min_z;
    UINT16 max_z;
    UINT8 windows;
    UINT32 serial;      // changes with the contents
};

static UINT32 list_serial;

static m2_list poly_lists[3];
static INT32 list_ok[3];
static INT32 list_hist[3];      // the lists of this frame and of the two before

// the list being built
static m2_poly *poly_list;
static m2_poly **poly_sorted_list;
static UINT32 poly_list_index;
static UINT32 poly_count_reg;       // the polygon count the i960 reads, from the last list
static UINT16 poly_min_z;
static UINT16 poly_max_z;

static INT16 crtc_xoffset;
static INT16 crtc_yoffset;
static INT16 render_xoffs;
static INT16 render_yoffs;

// what the 3d drawing reads, but the texture ram, latched at the frame start: the workers draw the
// frame's 3d while it runs
struct r3d_regs {
    INT32 crtc_x, crtc_y;
    INT32 xoffs, yoffs;
};
static r3d_regs r3d;
static UINT16 *R3DPal;      // the second half of the palette
static UINT16 *R3DXlat;
static UINT8 *R3DLuma;

static UINT32 *Frame3D;     // nScreenWidth x nScreenHeight
static UINT8 *Fill3D;
static UINT16 *BackDraw;    // the first category of the tilemaps, native resolution
static UINT16 *FrontDraw;   // the second category
static UINT8 *FrontCover;   // pixels of the first category drawn by tilemaps 0 and 1
static INT32 tile_lines_done;   // lines of BackDraw/FrontDraw drawn this frame

static INT32 render_workers_free();
static void render_run(void (*job)(INT32 part), INT32 parts);

static INT32 tile_job_y0, tile_job_y1, tile_job_parts;
static INT32 tile_skip;     // the frame isn't shown: its tilemaps aren't drawn

// high resolution rendering: the 3d is rasterized at the chosen size, the tilemaps are scaled up
static INT32 nHiresMode;        // 0 = native
static INT32 bHiresSharp;       // 2d layers: area filtered (sharp bilinear) instead of nearest
static float fHiresScaleX, fHiresScaleY;
static INT32 nHiresLodBias;     // mipmap level selection, log2 of the scale (8.8)
static INT32 *HiresMapX;        // first native pixel of each output one
static INT32 *HiresMapY;
static UINT16 *HiresWX;         // weight (0-256) of HiresMap[] pixel, the rest goes to the next one
static UINT16 *HiresWY;

#define HIRES_MAX_W     3840
#define M2_MAX_PARTS    8       // the render thread and up to 7 workers

struct hires_rows {             // per thread: 2 cached rows of each filtered layer
    UINT32 back[2][HIRES_MAX_W];
    UINT32 front[2][HIRES_MAX_W];
    UINT16 alpha[2][HIRES_MAX_W];
    UINT32 out[HIRES_MAX_W];
    INT32 back_tag[2], front_tag[2];
    UINT8 front_used[2];
};
static hires_rows *HiresRows;

static inline float u2f(UINT32 v) { float f; memcpy(&f, &v, 4); return f; }
static inline UINT32 f2u(float f) { UINT32 v; memcpy(&v, &f, 4); return v; }

// display list reader: the hardware reads the lists linearly, masked here to stay in the rams
struct geo_reader {
    const UINT32 *base;
    UINT32 mask;
    UINT32 idx;

    inline UINT32 next() { return base[idx++ & mask]; }
    inline float nextf() { return u2f(next()); }
};

// rasterizer
struct m2_texlevel {
    const UINT32 *sheet;
    UINT32 x, y;            // in the sheet
    UINT32 w, h;
};

struct m2_extra {
    m2_texlevel level[12];  // mipmaps, down to 2x2
    m2_texlevel micro;
    mutable UINT32 shade[128];  // rgb of each filtered texel value (>> 1), filled when first drawn
    UINT32 lumabase;
    UINT32 colorbase;
    UINT8 checker;
    UINT32 *texsheet[2];
    UINT32 texwidth;
    UINT32 texheight;
    UINT32 texx;
    UINT32 texy;
    UINT8 texwrapx;
    UINT8 texwrapy;
    UINT8 texmirrorx;
    UINT8 texmirrory;
    UINT8 utex;
    UINT8 utexminlod;
    UINT32 utexx;
    UINT32 utexy;
    INT32 texlod;
    UINT8 luma;
};

struct m2_extent {
    INT32 startx, stopx;
    float start[3];
    float dpdx[3];
};

struct m2_rect {
    INT32 minx, maxx, miny, maxy;   // inclusive
};

// the last 2x2 texels of a fetch site: magnified textures read the same ones over several pixels
struct m2_texcache {
    UINT32 ku, kv;
    UINT32 t[4];
};

struct m2_edge {
    const m2_vert *v1;
    const m2_vert *v2;
    float dxdy;
    float dpdy[3];
};

// render threads (thready.h): a job is split in bands of rows that the threads take in turn, the
// output doesn't depend on their number. the workers draw the frame's 3d while the frame runs,
// from the tables latched at its start: if the emulation writes the texture ram meanwhile, the
// frame's draw does it again
static threadystruct M2Workers[M2_MAX_PARTS - 1];
static INT32 nM2Workers = 0;
static INT32 nRenderParts = 1;
static void (*RenderJob)(INT32 part);
static volatile INT32 render_next;
static INT32 render_busy;

static UINT32 render_gen;       // changes with what the 3d drawing reads
static UINT32 frame3d_serial;   // the list in Frame3D (0: none), drawn with render_gen frame3d_gen
static UINT32 frame3d_gen;
static UINT32 async_serial;
static UINT32 async_gen;

static m2_list *draw_list;

// 317-0229 (Dead or Alive): word substitution, then prefix decompression of a
// window of the i960's ram, from MAME's sega_315_5838_comp_device (BSD-3, David Haywood,
// Samuel Neves, Peter Wilhelmsen, Morten Shearman Kirkegaard)
struct prot_0229_state {
    UINT16 tree[24];
    UINT8 dictionary[256];
    UINT8 tree_words;
    UINT16 dictionary_bytes;
    UINT8 upload_dictionary;
    UINT32 source;
    UINT16 word;
    UINT8 bits;
    UINT16 output;
    UINT8 abort;
    UINT8 dummy;            // dead or alive discards the first halfword read
    UINT8 status;
};

static INT32 prot_0229;
static UINT8 poly_fill;     // unloaded polygon rom
static prot_0229_state p229;
static UINT8 *DrvProtRAM;       // 0x01d80000, 32KB

// 315-5881 (Zero Gunner): decrypts from the ram at 0x01d80000, its registers at 0x01d90000
static INT32 prot_5881;

static void scsp_board_reset();

// rom types: 32-bit pairs, one rom per 16-bit half
#define ROM_I960        1
#define ROM_DATA        2
#define ROM_COPRO       3
#define ROM_POLY        4
#define ROM_TEX         5
#define ROM_COMM        6
#define ROM_M1SND       7
#define ROM_MPCM0       8
#define ROM_MPCM1       9
#define ROM_TGP         10
#define ROM_DRIVE       11
#define ROM_SCSP        12
#define ROM_SAMPLES     13
#define ROM_EEPROM      14
#define ROM_DSBPRG      15
#define ROM_DSBMPEG     16
#define ROM_BACKUP      17  // backup ram default
#define ROM_GTX         18  // daytona gtx: the banked data
#define ROM_AT(o)       (0x80 | (((o) >> 18) << 8)) // a pair loaded at o (256KB units) instead of after the previous one

static UINT32 PalRGB[0x2000];
static UINT32 OutLut[3][256];

static inline UINT32 rgb_lerp(UINT32 a, UINT32 b, UINT32 w) // w (0-256) for a
{
    if (a == b) return a;
    UINT32 rb = (((a & 0xff00ff) * w + (b & 0xff00ff) * (256 - w)) >> 8) & 0xff00ff;
    UINT32 g  = (((a & 0x00ff00) * w + (b & 0x00ff00) * (256 - w)) >> 8) & 0x00ff00;
    return rb | g;
}

static INT32 bOutRGB888;        // 32bpp 0x00rrggbb: the rows are composed in place

extern bool bBurnGunPositionalMode;

// sega rally checks car against car with an oriented box test only in practice (2 cars), the
// championship uses a 2.0 radius around each car, which lets them sink into each other. the
// optional patch turns the radius routine into a jump to the box routine; both addresses come
// from the game's own selector (ld mode ; st ; cmpibne 0,g4 ; lda radius ; st ; bx ; lda box ; st)
static INT32 srally_box_entry = -1; // word index of the radius routine entry in the work ram
static UINT32 srally_box_jump;      // branch from that entry to the box routine
static INT32 srally_box_search;     // a state was loaded: look for a patched entry to undo

#define SRALLY_BOX_ENTRY_OP 0x8c086080  // lda 0x80(sp),sp

// normalized output volumes. where a game has two sound boards, the scsp gets 5 (top skater), 9
// (manx tt) and 3 (stcc) times the other board's volume, measured on real cabinet recordings
struct sound_volume {
    const char *name;
    double scsp, m1snd, dsb;
};

static const sound_volume sound_volumes[] = {
    //  set          scsp  m1snd    dsb
    { "daytona",    1.00,  0.67,  1.00 },
    { "vcop",       1.00,  1.12,  1.00 },
    { "desert",     1.00,  0.67,  1.00 },
    { "vf2",        4.47,  1.00,  1.00 },
    { "srallyc",   10.59,  1.00,  1.00 },
    { "vcop2",     10.00,  1.00,  1.00 },
    { "manxtt",     3.58,  0.40,  1.00 },
    { "manxttc",    3.55,  1.00,  1.00 },
    { "motoraid",   4.47,  1.00,  1.00 },
    { "skytargt",   5.01,  1.00,  1.00 },
    { "fvipers",    3.98,  1.00,  1.00 },
    { "schamp",     5.01,  1.00,  1.00 },
    { "vstriker",   2.99,  1.00,  1.00 },
    { "lastbrnx",  11.22,  1.00,  1.00 },
    { "von",        2.82,  1.00,  1.00 },
    { "dynabb",     8.41,  1.00,  1.00 },
    { "indy500",    7.50,  1.00,  1.00 },
    { "sgt24h",     8.91,  1.00,  1.00 },
    { "gunblade",   4.22,  1.00,  1.00 },
    { "rchase2",    3.55,  1.00,  1.00 },
    { "doa",        3.35,  1.00,  1.00 },
    { "zerogun",   10.59,  1.00,  1.00 },
    { "overrev",   14.13,  1.00,  1.00 },
    { "stcc",       2.83,  1.00,  0.94 },
    { "hotd",       6.31,  1.00,  1.00 },
    { "topskatr",   2.65,  1.00,  0.53 },
    { "dynamcop",   3.35,  1.00,  1.00 },
    { "pltkids",    8.41,  1.00,  1.00 },
    { "hpyagu98",   4.73,  1.00,  1.00 },
    { "airwlkrs",   5.01,  1.00,  1.00 },
    { "dynabb97",   3.98,  1.00,  1.00 },
    { "waverunr",   3.98,  1.00,  1.00 },
    { "skisuprg",   4.73,  1.00,  1.00 },
    { "segawski",   5.31,  1.00,  1.00 },
    { "bel",        5.96,  1.00,  1.00 },
    { NULL,         1.00,  1.00,  1.00 }
};

// -----------------------------------------------------------------------------
// Inputs

#define A(a, b, c, d) {a, b, (UINT8*)(c), d}

static struct BurnInputInfo DaytonaInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    A("P1 Steering",    BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Accelerator", BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1" ),
    A("P1 Brake",       BIT_ANALOG_REL, &DrvAnalogPort2,"p1 fire 2" ),
    {"P1 Shift Up",     BIT_DIGITAL,    DrvJoy4 + 0,    "p1 fire 3" },
    {"P1 Shift Down",   BIT_DIGITAL,    DrvJoy4 + 1,    "p1 fire 4" },
    {"P1 VR1 (Red)",    BIT_DIGITAL,    DrvJoy1 + 5,    "p1 fire 5" },
    {"P1 VR2 (Blue)",   BIT_DIGITAL,    DrvJoy1 + 6,    "p1 fire 6" },
    {"P1 VR3 (Yellow)", BIT_DIGITAL,    DrvJoy1 + 7,    "p1 fire 7" },
    {"P1 VR4 (Green)",  BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 8" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 1,    "dip"       },
    {"Dip C",           BIT_DIPSWITCH,  DrvDips + 2,    "dip"       },
    {"Dip D",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Daytona)

static struct BurnInputInfo VcopInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"       },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"      },
    A("P1 Gun X",       BIT_ANALOG_REL, &DrvGun[0],     "mouse x-axis"  ),
    A("P1 Gun Y",       BIT_ANALOG_REL, &DrvGun[1],     "mouse y-axis"  ),
    {"P1 Trigger",      BIT_DIGITAL,    DrvJoy2 + 0,    "mouse button 1"},
    {"P1 Reload",       BIT_DIGITAL,    DrvJoy4 + 4,    "mouse button 2"},

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"       },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"      },
    A("P2 Gun X",       BIT_ANALOG_REL, &DrvGun[2],     "p2 x-axis"     ),
    A("P2 Gun Y",       BIT_ANALOG_REL, &DrvGun[3],     "p2 y-axis"     ),
    {"P2 Trigger",      BIT_DIGITAL,    DrvJoy2 + 1,    "p2 fire 1"     },
    {"P2 Reload",       BIT_DIGITAL,    DrvJoy4 + 5,    "p2 fire 2"     },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"         },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"       },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"          },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"           },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 1,    "dip"           },
    {"Dip C",           BIT_DIPSWITCH,  DrvDips + 2,    "dip"           },
    {"Dip D",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"           },
};

STDINPUTINFO(Vcop)

static struct BurnInputInfo Vf2InputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Guard",        BIT_DIGITAL,    DrvJoy2 + 2,    "p1 fire 1" },
    {"P1 Punch",        BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 2" },
    {"P1 Kick",         BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 3" },

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Guard",        BIT_DIGITAL,    DrvJoy3 + 2,    "p2 fire 1" },
    {"P2 Punch",        BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 2" },
    {"P2 Kick",         BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 3" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Vf2)

static struct BurnInputInfo SrallycInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 6,    "p1 start"  },
    A("P1 Steering",    BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Accelerator", BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1" ),
    A("P1 Brake",       BIT_ANALOG_REL, &DrvAnalogPort2,"p1 fire 2" ),
    {"P1 Shift Up",     BIT_DIGITAL,    DrvJoy4 + 0,    "p1 fire 3" },
    {"P1 Shift Down",   BIT_DIGITAL,    DrvJoy4 + 1,    "p1 fire 4" },
    {"P1 Hand Brake",   BIT_DIGITAL,    DrvJoy4 + 2,    "p1 fire 5" },
    {"P1 View Change",  BIT_DIGITAL,    DrvJoy1 + 5,    "p1 fire 6" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Srallyc)

static struct BurnInputInfo Vcop2InputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"       },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"      },
    A("P1 Gun X",       BIT_ANALOG_REL, &DrvGun[0],     "mouse x-axis"  ),
    A("P1 Gun Y",       BIT_ANALOG_REL, &DrvGun[1],     "mouse y-axis"  ),
    {"P1 Trigger",      BIT_DIGITAL,    DrvJoy2 + 0,    "mouse button 1"},
    {"P1 Reload",       BIT_DIGITAL,    DrvJoy4 + 4,    "mouse button 2"},

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"       },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"      },
    A("P2 Gun X",       BIT_ANALOG_REL, &DrvGun[2],     "p2 x-axis"     ),
    A("P2 Gun Y",       BIT_ANALOG_REL, &DrvGun[3],     "p2 y-axis"     ),
    {"P2 Trigger",      BIT_DIGITAL,    DrvJoy2 + 1,    "p2 fire 1"     },
    {"P2 Reload",       BIT_DIGITAL,    DrvJoy4 + 5,    "p2 fire 2"     },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"         },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"       },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"          },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"           },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"           },
};

STDINPUTINFO(Vcop2)

static struct BurnInputInfo DesertInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    A("P1 Steering",    BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Accelerator", BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1" ),
    A("P1 Turret",      BIT_ANALOG_REL, &DrvAnalogPort2,"p1 y-axis" ),
    {"P1 Machine Gun",  BIT_DIGITAL,    DrvJoy2 + 4,    "p1 fire 3" },
    {"P1 Cannon",       BIT_DIGITAL,    DrvJoy2 + 5,    "p1 fire 4" },
    {"P1 Shift",        BIT_DIGITAL,    DrvJoy4 + 0,    "p1 fire 5" },
    {"P1 VR1 (Blue)",   BIT_DIGITAL,    DrvJoy1 + 5,    "p1 fire 6" },
    {"P1 VR2 (Green)",  BIT_DIGITAL,    DrvJoy1 + 6,    "p1 fire 7" },
    {"P1 VR3 (Red)",    BIT_DIGITAL,    DrvJoy1 + 7,    "p1 fire 8" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 1,    "dip"       },
    {"Dip C",           BIT_DIPSWITCH,  DrvDips + 2,    "dip"       },
    {"Dip D",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Desert)

static struct BurnInputInfo ManxttInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start / VR",   BIT_DIGITAL,    DrvJoy1 + 6,    "p1 start"  },
    A("P1 Bank",        BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Accelerator", BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1" ),
    A("P1 Brake",       BIT_ANALOG_REL, &DrvAnalogPort2,"p1 fire 2" ),
    {"P1 Shift Up",     BIT_DIGITAL,    DrvJoy2 + 4,    "p1 fire 3" },
    {"P1 Shift Down",   BIT_DIGITAL,    DrvJoy2 + 5,    "p1 fire 4" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Manxtt)

static struct BurnInputInfo MotoraidInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start / VR",   BIT_DIGITAL,    DrvJoy1 + 6,    "p1 start"  },
    A("P1 Bank",        BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Accelerator", BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1" ),
    A("P1 Brake",       BIT_ANALOG_REL, &DrvAnalogPort2,"p1 fire 2" ),
    {"P1 Punch",        BIT_DIGITAL,    DrvJoy2 + 4,    "p1 fire 3" },
    {"P1 Kick",         BIT_DIGITAL,    DrvJoy2 + 5,    "p1 fire 4" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Motoraid)

static struct BurnInputInfo SkytargtInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 6,    "p1 start"  },
    A("P1 Stick X",     BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Stick Y",     BIT_ANALOG_REL, &DrvAnalogPort1,"p1 y-axis" ),
    {"P1 Machine Gun",  BIT_DIGITAL,    DrvJoy2 + 4,    "p1 fire 1" },
    {"P1 Missile",      BIT_DIGITAL,    DrvJoy2 + 5,    "p1 fire 2" },
    {"P1 View Change",  BIT_DIGITAL,    DrvJoy1 + 5,    "p1 fire 3" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Skytargt)

static struct BurnInputInfo SchampInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Punch",        BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Kick",         BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },
    {"P1 Barrier",      BIT_DIGITAL,    DrvJoy2 + 2,    "p1 fire 3" },

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Punch",        BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 1" },
    {"P2 Kick",         BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 2" },
    {"P2 Barrier",      BIT_DIGITAL,    DrvJoy3 + 2,    "p2 fire 3" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Schamp)

static struct BurnInputInfo VstrikerInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Short Pass",   BIT_DIGITAL,    DrvJoy2 + 2,    "p1 fire 1" },
    {"P1 Long Pass",    BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 2" },
    {"P1 Shoot",        BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 3" },

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Short Pass",   BIT_DIGITAL,    DrvJoy3 + 2,    "p2 fire 1" },
    {"P2 Long Pass",    BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 2" },
    {"P2 Shoot",        BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 3" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Vstriker)

static struct BurnInputInfo VonInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Left Up",      BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Left Down",    BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left Left",    BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Left Right",   BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Right Up",     BIT_DIGITAL,    DrvJoy3 + 5,    "p1 up 2" },
    {"P1 Right Down",   BIT_DIGITAL,    DrvJoy3 + 4,    "p1 down 2" },
    {"P1 Right Left",   BIT_DIGITAL,    DrvJoy3 + 7,    "p1 left 2" },
    {"P1 Right Right",  BIT_DIGITAL,    DrvJoy3 + 6,    "p1 right 2" },
    {"P1 Left Shot",    BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Left Dash",    BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },
    {"P1 Right Shot",   BIT_DIGITAL,    DrvJoy3 + 0,    "p1 fire 3" },
    {"P1 Right Dash",   BIT_DIGITAL,    DrvJoy3 + 1,    "p1 fire 4" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Von)

static struct BurnInputInfo DynabbInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Button 1",     BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Button 2",     BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },
    A("P1 Bat Swing",   BIT_ANALOG_REL, &DrvAnalogPort0,"p1 z-axis" ),

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Button 1",     BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 1" },
    {"P2 Button 2",     BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 2" },
    A("P2 Bat Swing",   BIT_ANALOG_REL, &DrvAnalogPort1,"p2 z-axis" ),

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Dynabb)

static struct BurnInputInfo Indy500InputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 6,    "p1 start"  },
    A("P1 Steering",    BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Accelerator", BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 1" ),
    A("P1 Brake",       BIT_ANALOG_REL, &DrvAnalogPort2,"p1 fire 2" ),
    {"P1 Shift Up",     BIT_DIGITAL,    DrvJoy2 + 4,    "p1 fire 3" },
    {"P1 Shift Down",   BIT_DIGITAL,    DrvJoy2 + 5,    "p1 fire 4" },
    {"P1 View 1",       BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 5" },
    {"P1 View 2",       BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 6" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Indy500)

static struct BurnInputInfo GunAnalogInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"       },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"      },
    A("P1 Gun X",       BIT_ANALOG_REL, &DrvGun[0],     "mouse x-axis"  ),
    A("P1 Gun Y",       BIT_ANALOG_REL, &DrvGun[1],     "mouse y-axis"  ),
    {"P1 Trigger",      BIT_DIGITAL,    DrvJoy2 + 0,    "mouse button 1"},

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"       },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"      },
    A("P2 Gun X",       BIT_ANALOG_REL, &DrvGun[2],     "p2 x-axis"     ),
    A("P2 Gun Y",       BIT_ANALOG_REL, &DrvGun[3],     "p2 y-axis"     ),
    {"P2 Trigger",      BIT_DIGITAL,    DrvJoy2 + 1,    "p2 fire 1"     },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"         },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"       },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"          },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"           },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"           },
};

STDINPUTINFO(GunAnalog)

static struct BurnInputInfo DoaInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Hold",         BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Punch",        BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },
    {"P1 Kick",         BIT_DIGITAL,    DrvJoy2 + 2,    "p1 fire 3" },

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Hold",         BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 1" },
    {"P2 Punch",        BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 2" },
    {"P2 Kick",         BIT_DIGITAL,    DrvJoy3 + 2,    "p2 fire 3" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Doa)

static struct BurnInputInfo ZerogunInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Button 1",     BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Button 2",     BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Button 1",     BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 1" },
    {"P2 Button 2",     BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 2" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Zerogun)

static struct BurnInputInfo TopskatrInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 6,    "p1 start"  },
    A("P1 Curving",     BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Slide Left",  BIT_ANALOG_REL, &DrvAnalogPort1,"p1 fire 5" ),
    A("P1 Slide Right", BIT_ANALOG_REL, &DrvAnalogPort3,"p1 fire 6" ),
    {"P1 Jump Front",   BIT_DIGITAL,    DrvJoy1 + 5,    "p1 fire 1" },
    {"P1 Jump Tail",    BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 2" },
    {"P1 Select Left",  BIT_DIGITAL,    DrvJoy1 + 7,    "p1 fire 3" },
    {"P1 Select Right", BIT_DIGITAL,    DrvJoy1 + 4,    "p1 fire 4" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Topskatr)

static struct BurnInputInfo DynamcopInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Punch",        BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Kick",         BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },
    {"P1 Jump",         BIT_DIGITAL,    DrvJoy2 + 2,    "p1 fire 3" },

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Punch",        BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 1" },
    {"P2 Kick",         BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 2" },
    {"P2 Jump",         BIT_DIGITAL,    DrvJoy3 + 2,    "p2 fire 3" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Dynamcop)

static struct BurnInputInfo AirwlkrsInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy4 + 0,    "p1 start"  },
    {"P1 Up",           BIT_DIGITAL,    DrvJoy2 + 5,    "p1 up"     },
    {"P1 Down",         BIT_DIGITAL,    DrvJoy2 + 4,    "p1 down"   },
    {"P1 Left",         BIT_DIGITAL,    DrvJoy2 + 7,    "p1 left"   },
    {"P1 Right",        BIT_DIGITAL,    DrvJoy2 + 6,    "p1 right"  },
    {"P1 Button 1",     BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Button 2",     BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },
    {"P1 Button 3",     BIT_DIGITAL,    DrvJoy2 + 2,    "p1 fire 3" },

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy4 + 1,    "p2 start"  },
    {"P2 Up",           BIT_DIGITAL,    DrvJoy3 + 5,    "p2 up"     },
    {"P2 Down",         BIT_DIGITAL,    DrvJoy3 + 4,    "p2 down"   },
    {"P2 Left",         BIT_DIGITAL,    DrvJoy3 + 7,    "p2 left"   },
    {"P2 Right",        BIT_DIGITAL,    DrvJoy3 + 6,    "p2 right"  },
    {"P2 Button 1",     BIT_DIGITAL,    DrvJoy3 + 0,    "p2 fire 1" },
    {"P2 Button 2",     BIT_DIGITAL,    DrvJoy3 + 1,    "p2 fire 2" },
    {"P2 Button 3",     BIT_DIGITAL,    DrvJoy3 + 2,    "p2 fire 3" },

    {"P3 Coin",         BIT_DIGITAL,    DrvJoy1 + 6,    "p3 coin"   },
    {"P3 Start",        BIT_DIGITAL,    DrvJoy4 + 2,    "p3 start"  },
    {"P3 Up",           BIT_DIGITAL,    DrvJoy5 + 5,    "p3 up"     },
    {"P3 Down",         BIT_DIGITAL,    DrvJoy5 + 4,    "p3 down"   },
    {"P3 Left",         BIT_DIGITAL,    DrvJoy5 + 7,    "p3 left"   },
    {"P3 Right",        BIT_DIGITAL,    DrvJoy5 + 6,    "p3 right"  },
    {"P3 Button 1",     BIT_DIGITAL,    DrvJoy5 + 0,    "p3 fire 1" },
    {"P3 Button 2",     BIT_DIGITAL,    DrvJoy5 + 1,    "p3 fire 2" },
    {"P3 Button 3",     BIT_DIGITAL,    DrvJoy5 + 2,    "p3 fire 3" },

    {"P4 Coin",         BIT_DIGITAL,    DrvJoy1 + 7,    "p4 coin"   },
    {"P4 Start",        BIT_DIGITAL,    DrvJoy4 + 3,    "p4 start"  },
    {"P4 Up",           BIT_DIGITAL,    DrvJoy6 + 5,    "p4 up"     },
    {"P4 Down",         BIT_DIGITAL,    DrvJoy6 + 4,    "p4 down"   },
    {"P4 Left",         BIT_DIGITAL,    DrvJoy6 + 7,    "p4 left"   },
    {"P4 Right",        BIT_DIGITAL,    DrvJoy6 + 6,    "p4 right"  },
    {"P4 Button 1",     BIT_DIGITAL,    DrvJoy6 + 0,    "p4 fire 1" },
    {"P4 Button 2",     BIT_DIGITAL,    DrvJoy6 + 1,    "p4 fire 2" },
    {"P4 Button 3",     BIT_DIGITAL,    DrvJoy6 + 2,    "p4 fire 3" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Airwlkrs)

static struct BurnInputInfo WaverunrInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 6,    "p1 start"  },
    A("P1 Handle Bar",  BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Roll",        BIT_ANALOG_REL, &DrvAnalogPort1,"p1 rx-axis"),
    A("P1 Accelerator", BIT_ANALOG_REL, &DrvAnalogPort2,"p1 fire 2" ),
    A("P1 Pitch",       BIT_ANALOG_REL, &DrvAnalogPort3,"p1 ry-axis"),
    {"P1 View",         BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Waverunr)

static struct BurnInputInfo SkisuprgInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    A("P1 Swing",       BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    A("P1 Inclining",   BIT_ANALOG_REL, &DrvAnalogPort1,"p1 y-axis" ),
    {"P1 Select 1",     BIT_DIGITAL,    DrvJoy1 + 6,    "p1 fire 1" },
    {"P1 Select 2",     BIT_DIGITAL,    DrvJoy1 + 7,    "p1 fire 2" },
    {"P1 Select 3",     BIT_DIGITAL,    DrvJoy1 + 4,    "p1 fire 3" },
    {"P1 Zoom Out",     BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 4" },
    {"P1 Zoom In",      BIT_DIGITAL,    DrvJoy1 + 5,    "p1 fire 5" },
    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Skisuprg)

static struct BurnInputInfo SegawskiInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    A("P1 Slide",       BIT_ANALOG_REL, &DrvAnalogPort0,"p1 x-axis" ),
    {"P1 Pitch Left",   BIT_DIGITAL,    DrvJoy2 + 2,    "p1 fire 1" },
    {"P1 Pitch Right",  BIT_DIGITAL,    DrvJoy2 + 3,    "p1 fire 2" },
    {"P1 Select Up",    BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 3" },
    {"P1 Select Down",  BIT_DIGITAL,    DrvJoy1 + 6,    "p1 fire 4" },
    {"P1 Set",          BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 5" },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Segawski)

static struct BurnInputInfo BelInputList[] = {
    {"P1 Coin",         BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"       },
    {"P1 Start",        BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"      },
    A("P1 Gun X",       BIT_ANALOG_REL, &DrvGun[0],     "mouse x-axis"  ),
    A("P1 Gun Y",       BIT_ANALOG_REL, &DrvGun[1],     "mouse y-axis"  ),
    {"P1 Trigger",      BIT_DIGITAL,    DrvJoy2 + 0,    "mouse button 1"},
    {"P1 Missile",      BIT_DIGITAL,    DrvJoy2 + 4,    "mouse button 2"},

    {"P2 Coin",         BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"       },
    {"P2 Start",        BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"      },
    A("P2 Gun X",       BIT_ANALOG_REL, &DrvGun[2],     "p2 x-axis"     ),
    A("P2 Gun Y",       BIT_ANALOG_REL, &DrvGun[3],     "p2 y-axis"     ),
    {"P2 Trigger",      BIT_DIGITAL,    DrvJoy2 + 1,    "p2 fire 1"     },
    {"P2 Missile",      BIT_DIGITAL,    DrvJoy2 + 5,    "p2 fire 2"     },

    {"Reset",           BIT_DIGITAL,    &DrvReset,      "reset"         },
    {"Service",         BIT_DIGITAL,    DrvJoy1 + 2,    "service"       },
    {"Test",            BIT_DIGITAL,    DrvJoy1 + 3,    "diag"          },
    {"Dip A",           BIT_DIPSWITCH,  DrvDips + 0,    "dip"           },
    {"Dip B",           BIT_DIPSWITCH,  DrvDips + 3,    "dip"           },
};

STDINPUTINFO(Bel)

static struct BurnInputInfo PowsledInputList[] = {
    {"P1 Coin",              BIT_DIGITAL,    DrvJoy1 + 0,    "p1 coin"   },
    {"P1 Start",             BIT_DIGITAL,    DrvJoy1 + 4,    "p1 start"  },
    A("P1 Right Pedal",      BIT_ANALOG_REL, &DrvAnalogPort0,"p1 z-axis" ),
    A("P1 Left Pedal",       BIT_ANALOG_REL, &DrvAnalogPort1,"p1 x-axis" ),
    {"P1 Entry",             BIT_DIGITAL,    DrvJoy2 + 0,    "p1 fire 1" },
    {"P1 Call",              BIT_DIGITAL,    DrvJoy2 + 1,    "p1 fire 2" },

    {"P2 Coin",              BIT_DIGITAL,    DrvJoy1 + 1,    "p2 coin"   },
    {"P2 Start",             BIT_DIGITAL,    DrvJoy1 + 5,    "p2 start"  },
    A("P2 Right Pedal",      BIT_ANALOG_REL, &DrvAnalogPort2,"p2 z-axis" ),
    A("P2 Left Pedal",       BIT_ANALOG_REL, &DrvAnalogPort3,"p2 x-axis" ),
    {"P2 Entry",             BIT_DIGITAL,    DrvJoy2 + 2,    "p2 fire 1" },
    {"P2 Call",              BIT_DIGITAL,    DrvJoy2 + 3,    "p2 fire 2" },

    {"Cancel Error",         BIT_DIGITAL,    DrvJoy1 + 7,    "p1 fire 3" },
    {"Cancel Network Check", BIT_DIGITAL,    DrvJoy5 + 1,    "p1 fire 4" },
    {"Reset",                BIT_DIGITAL,    &DrvReset,      "reset"     },
    {"Service",              BIT_DIGITAL,    DrvJoy1 + 3,    "service"   },
    {"Service 2",            BIT_DIGITAL,    DrvJoy1 + 6,    "service2"  },
    {"Test",                 BIT_DIGITAL,    DrvJoy1 + 2,    "diag"      },
    {"Dip A",                BIT_DIPSWITCH,  DrvDips + 0,    "dip"       },
    {"Dip B",                BIT_DIPSWITCH,  DrvDips + 3,    "dip"       },
};

STDINPUTINFO(Powsled)

#undef A

// -----------------------------------------------------------------------------
// Dip switches

static struct BurnDIPInfo DaytonaDIPList[]=
{
    {0x0f, 0xff, 0xff, 0xff, NULL       },
    {0x10, 0xff, 0xff, 0xff, NULL       },
    {0x11, 0xff, 0xff, 0xff, NULL       },
    {0x12, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x12)
};

STDDIPINFO(Daytona)

static struct BurnDIPInfo VcopDIPList[]=
{
    {0x0f, 0xff, 0xff, 0xff, NULL       },
    {0x10, 0xff, 0xff, 0xff, NULL       },
    {0x11, 0xff, 0xff, 0xff, NULL       },
    {0x12, 0xff, 0xff, 0x00, NULL       },

    {0   , 0xfe, 0   , 2   , "Reloading"        },
    {0x0f, 0x01, 0x01, 0x01, "Normal"           },
    {0x0f, 0x01, 0x01, 0x00, "Auto Reload"      },

    {0   , 0xfe, 0   , 2   , "Enemy Character"  },
    {0x0f, 0x01, 0x02, 0x02, "Normal"           },
    {0x0f, 0x01, 0x02, 0x00, "Robot"            },

    {0   , 0xfe, 0   , 2   , "No Enemies"       },
    {0x12, 0x01, 0x40, 0x00, "Off"              },
    {0x12, 0x01, 0x40, 0x40, "On"               },

    RESOLUTION_DIPS(0x12)
};

STDDIPINFO(Vcop)

static struct BurnDIPInfo Vf2DIPList[]=
{
    {0x15, 0xff, 0xff, 0xff, NULL       },
    {0x16, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x16)
};

STDDIPINFO(Vf2)

static struct BurnDIPInfo SrallycDIPList[]=
{
    {0x0d, 0xff, 0xff, 0xff, NULL       },
    {0x0e, 0xff, 0xff, 0x00, NULL       },

    {0   , 0xfd, 0   , 2   , "Car collisions"       },
    {0x0e, 0x01, 0x40, 0x00, "Original"         },
    {0x0e, 0x01, 0x40, 0x40, "Boxes in all modes"   },

    RESOLUTION_DIPS(0x0e)
};

STDDIPINFO(Srallyc)

static struct BurnDIPInfo Vcop2DIPList[]=
{
    {0x0f, 0xff, 0xff, 0xff, NULL       },
    {0x10, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x10)
};

STDDIPINFO(Vcop2)

static struct BurnDIPInfo Model2ASwDIPList[]=
{
    {0x0b, 0xff, 0xff, 0xff, NULL       },
    {0x0c, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x0c)
};

STDDIPINFO(Model2ASw)

static struct BurnDIPInfo VonDIPList[]=
{
    {0x12, 0xff, 0xff, 0xff, NULL       },
    {0x13, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x13)
};

STDDIPINFO(Von)

static struct BurnDIPInfo Indy500DIPList[]=
{
    {0x0d, 0xff, 0xff, 0xff, NULL       },
    {0x0e, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x0e)
};

STDDIPINFO(Indy500)

static struct BurnDIPInfo ZerogunDIPList[]=
{
    {0x13, 0xff, 0xff, 0xff, NULL       },
    {0x14, 0xff, 0xff, 0x00, NULL       },

    {0   , 0xfe, 0   , 2   , "Enable Debug Menu"    },
    {0x13, 0x01, 0x01, 0x01, "Off"              },
    {0x13, 0x01, 0x01, 0x00, "On"               },

    RESOLUTION_DIPS(0x14)
};

STDDIPINFO(Zerogun)

static struct BurnDIPInfo TopskatrDIPList[]=
{
    {0x0d, 0xff, 0xff, 0xff, NULL       },
    {0x0e, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x0e)
};

STDDIPINFO(Topskatr)

static struct BurnDIPInfo SkisuprgDIPList[]=
{
    {0x0c, 0xff, 0xff, 0xff, NULL       },
    {0x0d, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x0d)
};

STDDIPINFO(Skisuprg)

static struct BurnDIPInfo PltkidsDIPList[]=
{
    {0x13, 0xff, 0xff, 0xff, NULL       },
    {0x14, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x14)
};

STDDIPINFO(Pltkids)

static struct BurnDIPInfo AirwlkrsDIPList[]=
{
    {0x27, 0xff, 0xff, 0xff, NULL       },
    {0x28, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x28)
};

STDDIPINFO(Airwlkrs)

static struct BurnDIPInfo WaverunrDIPList[]=
{
    {0x0a, 0xff, 0xff, 0xff, NULL       },
    {0x0b, 0xff, 0xff, 0x00, NULL       },

    RESOLUTION_DIPS(0x0b)
};

STDDIPINFO(Waverunr)

// -----------------------------------------------------------------------------
// Emulation

static UINT32 maxx_read(UINT32 address, INT32 size)
{
    UINT32 o = address & 0xffff;

    // 16-bit reads of the upper word step a 4-bit counter and get the pic's answer
    if (o <= 0x1f && size == 2 && (o & 2)) {
        maxx_state = (maxx_state + 1) & 0x0f;
        if (!maxx_state) return 0x0007;
        return (maxx_state & 2) ? 0 : 0x0004;
    }

    UINT32 d = *(UINT32*)(DrvMainROM + 0x40000 + (o & ~3));
    d = BURN_ENDIAN_SWAP_INT32(d);
    if (size == 4) return d;
    if (size == 2) return (d >> ((o & 2) * 8)) & 0xffff;
    return (d >> ((o & 3) * 8)) & 0xff;
}

static UINT8 gtx_read_byte(UINT32 o)
{
    if (o == 0xffffc) gtx_state = 2;    // the data roms show through
    else if (o == 0xff00c || o == 0xf0003) gtx_state = 0;
    else if (o == 0xff000) gtx_state = 1;

    return DrvGtxROM[gtx_state * 0x100000 + o];
}

static UINT32 gtx_read(UINT32 address, INT32 size)
{
    UINT32 o = address & 0xfffff;
    UINT32 d = 0;
    for (INT32 i = 0; i < size; i++) d |= gtx_read_byte(o + i) << (i * 8);
    return d;
}

// interrupts / timers
static void irq_update()
{
    i960SetIRQLine(0, (intreq & 0x001) ? 1 : 0);
    i960SetIRQLine(1, (intreq & 0x002) ? 1 : 0);
    i960SetIRQLine(2, (intreq & 0x3fc) ? 1 : 0);
    i960SetIRQLine(3, (intreq & 0xc00) ? 1 : 0);
}

static void irq_raise(INT32 line)
{
    if (intena & (1 << line)) {
        intreq |= 1 << line;
        irq_update();
    }
}

// the sound board link interrupts while the usart can send or has received
static void sound_ready_check()
{
    if (M1UsartTxRdy(0) || M1UsartRxRdy(0)) irq_raise(10);
}

// the irq mask changes 80ns (2 cycles) after it's written: vcop2 re-enables the sound irq, then
// stores the new count of its sound queue, which the irq reads
static void intena_update()
{
    intena = intena_pending;
    sound_ready_check();
}

static void usart_write(INT32 offset, UINT8 data)
{
    if (offset) M1UsartControlWrite(0, data);
    else M1UsartDataWrite(0, data);
    sound_ready_check();
}

static void char_write_word(UINT32 offset, UINT16 data)
{
    UINT16 *p = (UINT16*)(DrvCharRAM + offset);
    if (BURN_ENDIAN_SWAP_INT16(*p) != data) {
        tile_flush();
        *p = BURN_ENDIAN_SWAP_INT16(data);
        sega_315_5292_char_written(offset);
    }
}

static inline INT32 is_charram(UINT32 address)
{
    return (address & 0xffe80000) == 0x01080000;
}

static inline INT32 is_tileram(UINT32 address)
{
    return (address & 0xffee0000) == 0x01000000;
}

static void tile_write_word(UINT32 offset, UINT16 data)
{
    UINT16 *p = (UINT16*)(DrvTileRAM + offset);
    if (BURN_ENDIAN_SWAP_INT16(*p) != data) {
        tile_flush();
        *p = BURN_ENDIAN_SWAP_INT16(data);
    }
}

// the timers count down at 25MHz, the i960's clock
static UINT32 timers_read(INT32 t)
{
    if (timer_run[t]) {
        UINT32 elapsed = (UINT32)(i960TotalCycles() - timer_start[t]);
        timer_val[t] = timer_orig[t] - elapsed;
    }
    return timer_val[t];
}

static void timers_write(INT32 t, UINT32 data)
{
    timer_val[t] = data;
    timer_orig[t] = data;
    timer_start[t] = i960TotalCycles();
    timer_run[t] = 1;

    // a count of 0 expires right away: overrev writes it with the timer's interrupt disabled to stop it
    if (data == 0) {
        timer_val[t] = 0xfffff;
        timer_run[t] = 0;
        irq_raise(t + 2);
    }
}

// cycles to the next timer expiry (0x7fffffff: none)
static INT32 timers_next_event()
{
    INT32 next = 0x7fffffff;
    INT32 now = i960TotalCycles();

    for (INT32 t = 0; t < 4; t++) {
        if (!timer_run[t]) continue;
        INT64 left = (INT64)timer_orig[t] - (INT64)(now - timer_start[t]);
        if (left < 1) left = 1;
        if (left < next) next = (INT32)left;
    }

    return next;
}

static void timers_check()
{
    INT32 now = i960TotalCycles();

    for (INT32 t = 0; t < 4; t++) {
        if (!timer_run[t]) continue;
        if ((INT64)(now - timer_start[t]) >= (INT64)timer_orig[t]) {
            timer_val[t] = 0xfffff;
            timer_run[t] = 0;
            irq_raise(t + 2);
        }
    }
}

static inline void fifo_push(copro_fifo *f, UINT32 v)
{
    if (f->count >= FIFO_BUF) return;
    f->data[(f->rd + f->count) % FIFO_BUF] = v;
    f->count++;
}

static inline UINT32 fifo_pop(copro_fifo *f)
{
    if (f->count == 0) return 0;
    UINT32 v = f->data[f->rd];
    f->rd = (f->rd + 1) % FIFO_BUF;
    f->count--;
    return v;
}

// the sharc polls the fifos: flag 0 = input empty, flag 1 = output full
static inline void sharc_flags_update()
{
    sharcSetFlagInput(0, fifo_empty(&fifo_in));
    sharcSetFlagInput(1, fifo_out.count >= FIFO_SIZE);
}

static inline INT32 tgp_target()
{
    return (INT32)(((INT64)i960TotalCycles() * copro_ratio_num()) / copro_ratio_den());
}

// run the copro up to the current i960 time (it runs lazily, behind the i960)
static void tgp_sync()
{
    INT32 todo = tgp_target() - copro_total_cycles();
    if (todo > 0) {
        if (tgp_halted) copro_idle(todo);
        else copro_run(todo);
    }
}

// the i960 is stalled on a fifo: run the tgp until it unblocks it, and catch the i960 up to the tgp
static void tgp_wait(INT32 for_output)
{
    tgp_sync();

    INT32 waited = 0;

    while (waited < 200000) {
        if (for_output) {
            if (!fifo_empty(&fifo_out)) break;
            if (tgp_wait_in || tgp_halted) break;
        } else {
            if (fifo_in.count < FIFO_SIZE) break;
            if (tgp_wait_out || tgp_halted) break;
        }

        tgp_i960_waiting = for_output ? 1 : 2;
        copro_run(400);
        tgp_i960_waiting = 0;

        INT32 behind = (INT32)(((INT64)copro_total_cycles() * copro_ratio_den() + copro_ratio_num() - 1) / copro_ratio_num()) - i960TotalCycles();
        if (behind > 0) {
            i960BurnCycles(behind);
            waited += behind;
        }
    }
}

static UINT32 tgp_fifo_in_read()
{
    if (fifo_empty(&fifo_in)) {
        tgp_stall();
        tgp_set_halt(1);
        tgp_wait_in = 1;
        return 0;
    }

    if (tgp_i960_waiting == 2) copro_run_end();

    return fifo_pop(&fifo_in);
}

static void tgp_fifo_out_write(UINT32 data)
{
    fifo_push(&fifo_out, data);

    if (tgp_i960_waiting == 1) copro_run_end();

    if (fifo_out.count >= FIFO_SIZE) {
        tgp_set_halt(1);
        tgp_wait_out = 1;
    }
}

static INT32 tgpx4_fifo_status(INT32 which)
{
    switch (which) {
        case MB86235_FIFO_IFF: return fifo_in.count >= FIFO_SIZE;
        case MB86235_FIFO_IFE: return fifo_empty(&fifo_in);
        case MB86235_FIFO_OFF: return fifo_out.count >= FIFO_SIZE;
        case MB86235_FIFO_OFE: return fifo_empty(&fifo_out);
    }
    return 0;
}

static void tgpx4_fifo_clear(INT32 which)
{
    if (which & MB86235_FIFO_IN) memset(&fifo_in, 0, sizeof(fifo_in));
    if (which & MB86235_FIFO_OUT) {
        memset(&fifo_out, 0, sizeof(fifo_out));
        tgp_wait_out = 0;
    }
}

// sharc side: it checks the flags first, an empty fifo reads 0 and a full one drops the write
static UINT32 sharc_fifo_in_read()
{
    if (fifo_empty(&fifo_in)) return 0;

    if (tgp_i960_waiting == 2) sharcRunEnd();

    UINT32 v = fifo_pop(&fifo_in);
    sharc_flags_update();
    return v;
}

static void sharc_fifo_out_write(UINT32 data)
{
    if (fifo_out.count >= FIFO_SIZE) return;

    fifo_push(&fifo_out, data);
    sharc_flags_update();

    if (tgp_i960_waiting == 1) sharcRunEnd();
}

static UINT32 i960_fifo_pop()
{
    if (board_2b) tgp_sync();

    if (fifo_empty(&fifo_out)) tgp_wait(1);

    UINT32 v = fifo_pop(&fifo_out);

    if (board_2b) {
        sharc_flags_update();
        return v;
    }

    if (tgp_wait_out && fifo_out.count < FIFO_SIZE) {
        tgp_sync();
        tgp_wait_out = 0;
        if (!tgp_halted) tgp_set_halt(0);
    }

    return v;
}

static void i960_fifo_push(UINT32 data)
{
    tgp_sync();

    if (fifo_in.count >= FIFO_SIZE) tgp_wait(0);

    fifo_push(&fifo_in, data);

    if (board_2b) {
        sharc_flags_update();
        return;
    }

    if (tgp_wait_in) {
        tgp_wait_in = 0;
        if (!tgp_halted) tgp_set_halt(0);
    }
}

static void copro_halt()
{
    tgp_sync();
    tgp_halted = 1;
    if (!board_2b) tgp_set_halt(1);
}

// the sharc isn't reset: its program came through the external port dma while it was halted
static void copro_boot()
{
    tgp_sync();
    tgp_halted = 0;
    tgp_wait_in = tgp_wait_out = 0;
    if (board_2b) return;
    if (board_2c) {
        mb86235Reset();
        mb86235SetHalt(0);
        return;
    }
    mb86233Reset();
    mb86233SetHalt(0);
}

static void copro_ctl1_write(UINT32 data)
{
    if ((data ^ coproctl) == 0x80000000) {
        if (data & 0x80000000) {
            coprocnt = 0;
            copro_halt();
        } else {
            copro_boot();
        }
    }

    coproctl = data;
}

static void copro_fifo_write(UINT32 data)
{
    if (coproctl & 0x80000000) {
        if (board_2b) sharcExternalDmaWrite(coprocnt, data & 0xffff);
        else if (board_2c) {
            // 64-bit words, low half first
            UINT64 &w = DrvTgpx4Program[(coprocnt >> 1) & 0xfff];
            if (coprocnt & 1) w = (w & 0xffffffffULL) | ((UINT64)data << 32);
            else w = (w & 0xffffffff00000000ULL) | data;
        }
        else DrvTgpProgram[coprocnt & 0xfff] = data;
        coprocnt++;
    } else {
        i960_fifo_push(data);
    }
}

static void copro_function_port_write(UINT32 offset, UINT32 data)
{
    UINT32 d = data & 0x800fffff;
    UINT32 a = (offset >> 2) & 0xff;
    d |= a << 23;

    i960_fifo_push(d);
}

// tgp memory spaces
static UINT32 tgp_memory_read(UINT32 offset)
{
    UINT32 adr = (tgp_bank & 0xff0000) | offset;

    if (adr & 0x800000) return DrvCoproData[adr & 0x1fffff];
    if (adr & 0x400000) return DrvBufferRAM[adr & 0x7fff];

    return 0;
}

static void tgp_memory_write(UINT32 offset, UINT32 data)
{
    UINT32 adr = (tgp_bank & 0xff0000) | offset;

    if (adr & 0x400000) DrvBufferRAM[adr & 0x7fff] = data;
}

static UINT32 tgp_io_read(UINT32 address)
{
    address &= 0xffff;

    // the banked memory covers the table ports while it is enabled
    if (tgp_bank & 0xc00000) return tgp_memory_read(address);

    switch (address) {
        case 0x20: case 0x21: case 0x22: case 0x23: {   // sin / cos
            UINT32 ang = tgp_sincos_base + (address & 3) * 0x4000;
            UINT32 index = ang & 0x3fff;
            if (ang & 0x4000) {
                INT32 i = 0x4000 - (INT32)index;
                index = (i < 0x3fff) ? i : 0x3fff;
            }
            UINT32 result = DrvTgpTables[index];
            if (ang & 0x8000) result ^= 0x80000000;
            return result;
        }

        case 0x24: case 0x25: case 0x26: case 0x27: {   // atan
            UINT8 ie = 0x88 - (tgp_atan_base[3] >> 23);
            INT32 s0 = (tgp_atan_base[0] & 0x80000000) ? 1 : 0;
            INT32 s1 = (tgp_atan_base[1] & 0x80000000) ? 1 : 0;
            INT32 s2 = ((tgp_atan_base[0] & 0x7fffffff) <= (tgp_atan_base[1] & 0x7fffffff)) ? 1 : 0;

            UINT32 im = tgp_atan_base[3] & 0x7fffff;
            UINT32 index = (ie <= 0x17) ? ((im | 0x800000) >> ie) : 0;
            if (index == 0x4000) index = 0x3fff;

            UINT32 result = DrvTgpTables[index | 0x4000];

            if (s0 ^ s1 ^ s2) result >>= 16;
            if (s2) result += 0x4000;
            if ((s0 && !s2) || (s1 && s2)) result += 0x8000;

            return result & 0xffff; // a 16-bit angle, each table entry holds two
        }

        case 0x28: case 0x29: {     // 1/x
            UINT32 index = ((tgp_inv_base >> 9) & 0x3ffe) | (address & 1);
            UINT32 result = DrvTgpTables[index | 0x8000];
            UINT8 bexp = (tgp_inv_base >> 23) & 0xff;
            UINT8 exp = (result >> 23) + (0x7f - bexp);
            result = (result & 0x007fffff) | (exp << 23);
            if ((tgp_inv_base & 0x80000000) && (address & 1)) result |= 0x80000000;
            return result;
        }

        case 0x2a: case 0x2b: {     // 1/sqrt(x)
            UINT32 index = 0x2000 ^ (((tgp_isqrt_base >> 10) & 0x3ffe) | (address & 1));
            UINT32 result = DrvTgpTables[index | 0xc000];
            UINT8 bexp = (tgp_isqrt_base >> 24) & 0x7f;
            UINT8 exp = (result >> 23) + (0x3f - bexp);
            result = (result & 0x807fffff) | (exp << 23);
            if (!(address & 1)) result &= 0x7fffffff;
            return result;
        }
    }

    return 0;
}

static void tgp_io_write(UINT32 address, UINT32 data)
{
    address &= 0xffff;

    if (tgp_bank & 0xc00000) {
        tgp_memory_write(address, data);
        return;
    }

    switch (address) {
        case 0x20: case 0x21: case 0x22: case 0x23:
            tgp_sincos_base = data;
            return;

        case 0x24: case 0x25: case 0x26: case 0x27:
            tgp_atan_base[address & 3] = data;
            mb86233SetGPIO(0, ((tgp_atan_base[0] & 0x7fffffff) <= (tgp_atan_base[1] & 0x7fffffff)) ? 1 : 0);
            return;

        case 0x28: case 0x29:
            tgp_inv_base = data;
            return;

        case 0x2a: case 0x2b:
            tgp_isqrt_base = data;
            return;
    }

}

static UINT32 tgp_rf_read(UINT32 reg)
{
    if (reg == 1) return tgp_fifo_in_read();
    return 0;
}

static void tgp_rf_write(UINT32 reg, UINT32 data)
{
    switch (reg) {
        case 2: tgp_fifo_out_write(data); return;
        case 3: tgp_bank = data; return;
    }
}

static UINT32 tgp_data_read(UINT32)
{
    return 0;
}

static void tgp_data_write(UINT32, UINT32)
{
}

// geometrizer input
static void push_geo_data(UINT32 data)
{
    DrvBufferRAM[(geo_write_start / 4) & 0x7fff] = data;
    geo_write_start += 4;
}

static UINT32 geo_read(UINT32 address)
{
    address &= 0x3fff;
    if (address == 0x2008) return geo_write_start;
    if (address == 0x3008) return geo_read_start;
    return 0;
}

static void geo_write(UINT32 address, UINT32 data)
{
    address &= 0x3fff;

    if (address < 0x1000) {
        if (data & 0x80000000) {
            UINT32 r = data & 0x800fffff;
            r |= ((address >> 4) & 0x3f) << 23;
            push_geo_data(r);
        } else if ((address & 0xf) == 0) {
            UINT32 r = data & 0x000fffff;
            r |= ((address >> 4) & 0x3f) << 23;
            if ((address >> 4) & 0xc0) {
                if (((address >> 4) & 0x3f) == 1) r |= ((address >> 10) & 3) << 29; // eye mode (sega rally)
            }
            push_geo_data(r);
        }
    } else if (address == 0x1008) {
        geo_write_start = data & 0xfffff;
    } else if (address == 0x3008) {
        geo_read_start = data & 0xfffff;
    }
}

static void geo_ctl1_write(UINT32 data)
{
    if ((data ^ geoctl) == 0x80000000 && (data & 0x80000000)) geocnt = 0;
    geoctl = data;
}

static void geo_prg_write(UINT32 data)
{
    if (geoctl & 0x80000000) geocnt++;
    else push_geo_data(data);
}

static void gamma_init()
{
    // monitor calibration, as MAME: black level 64, full scale at 255
    for (INT32 i = 0; i < 256; i++) {
        INT32 v = ((i - 64) * 255) / 191;
        gamma_table[i] = (v < 0) ? 0 : v;
    }
}

// the tilemaps are drawn as the beam reaches the lines: games change them outside vblank
// (Gunblade NY clears and redraws its credit text across the frame boundary)
static void tile_draw_band(INT32 y0, INT32 y1)
{
    memset(BackDraw + y0 * SCREEN_W, 0, (y1 - y0) * SCREEN_W * sizeof(UINT16));
    memset(FrontCover + y0 * SCREEN_W, 0, (y1 - y0) * SCREEN_W);
    if (nBurnLayer & 1) {
        sega_315_5292_draw_layer_lines(6, 1, BackDraw, y0, y1);
        sega_315_5292_draw_layer_lines(4, 1, BackDraw, y0, y1);
        sega_315_5292_draw_layer_lines(2, 0, BackDraw, y0, y1, FrontCover, 1);
        sega_315_5292_draw_layer_lines(0, 0, BackDraw, y0, y1, FrontCover, 1);
    }

    // the second category goes over the 3d
    memset(FrontDraw + y0 * SCREEN_W, 0, (y1 - y0) * SCREEN_W * sizeof(UINT16));
    if (nBurnLayer & 4) {
        sega_315_5292_draw_layer_lines(7, 0, FrontDraw, y0, y1);
        sega_315_5292_draw_layer_lines(5, 0, FrontDraw, y0, y1);

        // the layers resolve among themselves first: a first category pixel of tilemaps 0 and 1
        // hides the second category of tilemaps 2 and 3 (vcop2 stage select, zero gunner ranking)
        for (INT32 i = y0 * SCREEN_W; i < y1 * SCREEN_W; i++) {
            if (FrontCover[i]) FrontDraw[i] = 0;
        }

        sega_315_5292_draw_layer_lines(3, 0, FrontDraw, y0, y1);
        sega_315_5292_draw_layer_lines(1, 0, FrontDraw, y0, y1);
    }
}

static void tile_lines_job(INT32 part)
{
    INT32 n = tile_job_y1 - tile_job_y0;
    tile_draw_band(tile_job_y0 + n * part / tile_job_parts, tile_job_y0 + n * (part + 1) / tile_job_parts);
}

static void tile_draw_lines(INT32 y1)
{
    INT32 y0 = tile_lines_done;
    if (y1 > SCREEN_H) y1 = SCREEN_H;
    if (y1 <= y0 || tile_skip) return;

    sega_315_5292_update();

    // most of a frame's lines are drawn at once: by the workers too, if they aren't on the 3d
    if (y1 - y0 >= 32 && render_workers_free()) {
        tile_job_y0 = y0;
        tile_job_y1 = y1;
        tile_job_parts = (y1 - y0) / 8;
        render_run(tile_lines_job, tile_job_parts);
    } else {
        tile_draw_band(y0, y1);
    }

    tile_lines_done = y1;
}

// before a write to the tile or char ram: the lines the beam has passed use the old data
static void tile_flush()
{
    if (tile_lines_done < SCREEN_H) {
        INT32 cyc = i960TotalCycles();
        if (cyc > 0) tile_draw_lines((INT32)(((INT64)cyc * VTOTAL) / I960_CYCLES_FRAME));
    }
}

#define pz p[0]
#define pu p[1]
#define pv p[2]

static inline void transform_point(m2_vert *point, const float *matrix)
{
    float tx = (point->x * matrix[0]) + (point->y * matrix[3]) + (point->pz * matrix[6]) + (matrix[9]);
    float ty = (point->x * matrix[1]) + (point->y * matrix[4]) + (point->pz * matrix[7]) + (matrix[10]);
    float tz = (point->x * matrix[2]) + (point->y * matrix[5]) + (point->pz * matrix[8]) + (matrix[11]);

    point->x = tx;
    point->y = ty;
    point->pz = tz;
}

static inline void transform_vector(m2_vert *vector, const float *matrix)
{
    float tx = (vector->x * matrix[0]) + (vector->y * matrix[3]) + (vector->pz * matrix[6]);
    float ty = (vector->x * matrix[1]) + (vector->y * matrix[4]) + (vector->pz * matrix[7]);
    float tz = (vector->x * matrix[2]) + (vector->y * matrix[5]) + (vector->pz * matrix[8]);

    vector->x = tx;
    vector->y = ty;
    vector->pz = tz;
}

static inline void normalize_vector(m2_vert *vector)
{
    float n = sqrtf((vector->x * vector->x) + (vector->y * vector->y) + (vector->pz * vector->pz));

    if (n) {
        float oon = 1.0f / n;
        vector->x *= oon;
        vector->y *= oon;
        vector->pz *= oon;
    }
}

static inline float dot_product(const m2_vert &v1, const m2_vert &v2)
{
    return (v1.x * v2.x) + (v1.y * v2.y) + (v1.pz * v2.pz);
}

static inline void vector_cross3(m2_vert *dst, const m2_vert *v0, const m2_vert *v1, const m2_vert *v2)
{
    float p1x = v1->x - v0->x, p1y = v1->y - v0->y, p1z = v1->pz - v0->pz;
    float p2x = v2->x - v0->x, p2y = v2->y - v0->y, p2z = v2->pz - v0->pz;

    dst->x = (p1y * p2z) - (p1z * p2y);
    dst->y = (p1z * p2x) - (p1x * p2z);
    dst->pz = (p1x * p2y) - (p1y * p2x);
}

static inline void apply_focus(m2_vert *p0)
{
    p0->x *= geo.focus.x;
    p0->y *= geo.focus.y;
}

static inline float clampf(float v, float lo, float hi)
{
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

// 1.8.23 float to 4.12 float
static UINT16 float_to_zval(float floatval, INT32 z_adjust)
{
    INT32 fpint = (INT32)f2u(floatval);
    INT32 exponent = ((fpint >> 23) & 0xff) - ((z_adjust >> 23) & 0xff);
    UINT32 mantissa = fpint & 0x7fffff;

    mantissa += 0x400;
    if (mantissa > 0x7fffff) {
        exponent++;
        mantissa = (mantissa & 0x7fffff) >> 1;
    }
    mantissa >>= 11;

    if (fpint < 0) return 0x0000;

    if (exponent < -12) return 0x0000;
    else if (exponent < 0) return (mantissa | 0x1000) >> -exponent;
    else if (exponent < 15) return ((exponent + 1) << 12) | mantissa;
    else return 0xffff;
}

static INT32 clip_polygon(const m2_vert *v, INT32 num_vertices, m2_vert *vout, const m2_plane &clip_plane)
{
    INT32 outcount = 0;

    const m2_vert *cur = v;
    m2_vert *out = vout;

    float curdot = dot_product(*cur, clip_plane.normal);
    INT32 curin = (curdot >= clip_plane.distance) ? 1 : 0;

    for (INT32 i = 0; i < num_vertices; i++)
    {
        INT32 nextvert = (i + 1) % num_vertices;

        if (curin && outcount < 8) out[outcount++] = *cur;

        float nextdot = dot_product(v[nextvert], clip_plane.normal);
        INT32 nextin = (nextdot >= clip_plane.distance) ? 1 : 0;

        // add a vertex where the edge crosses the plane
        // a self-intersecting quad can cross a plane more than twice, the output is capped
        if ((curin != nextin) && (curdot == curdot) && (nextdot == nextdot) && outcount < 8)
        {
            float scale = (clip_plane.distance - curdot) / (nextdot - curdot);

            out[outcount].x = cur->x + ((v[nextvert].x - cur->x) * scale);
            out[outcount].y = cur->y + ((v[nextvert].y - cur->y) * scale);
            out[outcount].pz = cur->pz + ((v[nextvert].pz - cur->pz) * scale);
            out[outcount].pu = cur->pu + ((v[nextvert].pu - cur->pu) * scale);
            out[outcount].pv = cur->pv + ((v[nextvert].pv - cur->pv) * scale);
            outcount++;
        }

        curdot = nextdot;
        curin = nextin;
        cur++;
    }

    return outcount;
}

// float to int conversion with the x86 result for out of range values
static inline INT32 float_to_int(double v)
{
    if (!(v < 2147483648.0) || !(v >= -2147483648.0)) return (INT32)0x80000000;
    return (INT32)v;
}

static INT32 check_culling(UINT32 attr, float min_z, float max_z)
{
    // back face, not double sided
    if (((attr >> 17) & 1) == 0 && (raster.command_buffer[9] & 0x00800000)) return 1;

    if (((attr >> 8) & 3) == 0) return 1;

    if (raster.master_z_clip != 0xff && float_to_int(1.0 / min_z) > raster.master_z_clip) return 1;

    if (max_z < 0) return 1;

    return 0;
}

static void raster_frame_start()
{
    poly_list_index = 0;
    memset(poly_sorted_list, 0, 0x10000 * sizeof(m2_poly*));
    poly_min_z = 0xffff;
    poly_max_z = 0;
    raster.polygon_z = 1e10;    // for the "previous z" mode at the start of the list
    raster.cur_window = 0;
}

static void process_polygon(INT32 num_verts, UINT32 attr)
{
    UINT32 *cb = raster.command_buffer;
    m2_vert v[4];
    memset(v, 0, sizeof(v));

    v[1].x = u2f(cb[2] << 8);
    v[1].y = u2f(cb[3] << 8);
    v[1].pz = u2f(cb[4] << 8);

    v[0].x = u2f(cb[5] << 8);
    v[0].y = u2f(cb[6] << 8);
    v[0].pz = u2f(cb[7] << 8);

    v[2].x = u2f(cb[11] << 8);
    v[2].y = u2f(cb[12] << 8);
    v[2].pz = u2f(cb[13] << 8);

    if (num_verts == 4) {
        v[3].x = u2f(cb[14] << 8);
        v[3].y = u2f(cb[15] << 8);
        v[3].pz = u2f(cb[16] << 8);
    } else {
        // a triangle's P1(n) is P0(n)
        cb[14] = cb[11];
        cb[15] = cb[12];
        cb[16] = cb[13];
    }

    float min_z = v[0].pz, max_z = v[0].pz;
    for (INT32 i = 1; i < num_verts; i++) {
        if (v[i].pz < min_z) min_z = v[i].pz;
        if (v[i].pz > max_z) max_z = v[i].pz;
    }

    // texture points
    for (INT32 i = 0; i < num_verts; i++) {
        UINT32 a = cb[0] + i * 2;
        if (cb[0] & 0x800000) {
            v[i].pv = RasterTexRAM[(a + 0) & 0xffff];
            v[i].pu = RasterTexRAM[(a + 1) & 0xffff];
        } else {
            v[i].pv = DrvTexROM[(a + 0) & 0x7fffff];
            v[i].pu = DrvTexROM[(a + 1) & 0x7fffff];
        }
    }
    cb[0] += num_verts * 2;

    // texture header
    UINT16 texheader[4];
    for (INT32 i = 0; i < 4; i++) {
        UINT32 a = cb[1] + i;
        texheader[i] = (cb[1] & 0x800000) ? RasterTexRAM[a & 0xffff] : DrvTexROM[a & 0x7fffff];
    }

    INT32 tho = (attr >> 12) & 0x1f;
    if (tho & 0x10) tho -= 0x20;
    cb[1] += tho * 4;

    UINT8 luma = (cb[9] >> 15) & 0xff;

    INT32 texlod = ((cb[10] >> 8) & 0x7f80) - 0x3f80;
    texlod += RasterLogRAM[cb[10] & 0x7fff];

    INT32 cull = check_culling(attr, min_z, max_z);

    float zvalue;
    switch ((attr >> 10) & 3) {
        case 0: zvalue = raster.polygon_z; break;   // previous
        case 1: zvalue = min_z; break;
        case 2: zvalue = max_z; break;
        default: zvalue = 1e10; break;
    }

    raster.polygon_z = zvalue;

    if (!cull && poly_list_index < MAX_POLYGONS)
    {
        m2_vert verts_in[8], verts_out[8];
        INT32 clipped_verts = num_verts;

        for (INT32 i = 0; i < num_verts; i++) verts_in[i] = v[i];

        for (INT32 i = 0; i < 4; i++) {
            clipped_verts = clip_polygon(verts_in, clipped_verts, verts_out, raster.clip_plane[raster.center_sel][i]);
            for (INT32 j = 0; j < clipped_verts; j++) verts_in[j] = verts_out[j];
        }

        if (clipped_verts > 2)
        {
            UINT16 z = float_to_zval(zvalue, raster.z_adjust);

            m2_poly *poly = &poly_list[poly_list_index++];

            poly->z = z;
            for (INT32 i = 0; i < 4; i++) poly->texheader[i] = texheader[i];
            poly->luma = luma;
            poly->texlod = texlod;
            for (INT32 i = 0; i < 4; i++) poly->viewport[i] = raster.viewport[i];
            poly->center[0] = raster.center[raster.center_sel][0];
            poly->center[1] = raster.center[raster.center_sel][1];
            poly->window = raster.cur_window;
            poly->num_vertices = clipped_verts;
            for (INT32 i = 0; i < clipped_verts; i++) poly->v[i] = verts_out[i];

            poly->next = poly_sorted_list[z];
            poly_sorted_list[z] = poly;

            if (z < poly_min_z) poly_min_z = z;
            if (z > poly_max_z) poly_max_z = z;
        }
    }

    // linking
    switch ((attr >> 8) & 3) {
        case 0:
        case 2: // P0(n) -> P0(n-1), P1(n) -> P1(n-1)
            for (INT32 i = 0; i < 6; i++) cb[2 + i] = cb[11 + i];
            break;

        case 1: // P0(n) -> P1(n-1)
            for (INT32 i = 0; i < 3; i++) cb[5 + i] = cb[11 + i];
            break;

        case 3: // P1(n) -> P0(n-1)
            for (INT32 i = 0; i < 3; i++) cb[2 + i] = cb[14 + i];
            break;
    }
}

static inline INT16 sext12(UINT32 v)
{
    v &= 0xfff;
    return (v & 0x800) ? -(INT16)(0x800 - (v & 0x7ff)) : (INT16)v;
}

static void raster_push(UINT32 input)
{
    if (raster.cur_command == 0)
    {
        raster.cur_command = input & 0x0f;
        raster.command_index = 0;

        if (raster.cur_command == 1) {
            raster.reverse = (input >> 4) & 1;
            raster.center_sel = (input >> 6) & 3;
        }
        return;
    }

    if (raster.command_index >= 32) raster.command_index = 31;  // malformed lists
    raster.command_buffer[raster.command_index++] = input;

    switch (raster.cur_command)
    {
        case 0x01:  // polygon data
        {
            if (raster.command_index < 9) return;

            UINT32 attr = raster.command_buffer[8];

            if ((attr & 3) == 0) {
                raster.cur_command = 0;
                return;
            }

            if (attr & 1) {
                if (raster.command_index < 17) return;
                process_polygon(4, attr);
            } else {
                if (raster.command_index < 14) return;
                process_polygon(3, attr);
            }

            raster.command_index = 8;
        }
        break;

        case 0x03:  // window data
        {
            if (raster.command_index < 6) return;

            UINT32 *cb = raster.command_buffer;
            raster.viewport[0] = sext12(cb[0] >> 12);
            raster.viewport[1] = sext12(cb[0]);
            raster.viewport[2] = sext12(cb[1] >> 12);
            raster.viewport[3] = sext12(cb[1]);

            for (INT32 i = 0; i < 4; i++)
            {
                raster.center[i][0] = sext12(cb[2 + i] >> 12);
                raster.center[i][1] = sext12(cb[2 + i]);

                float left_plane = (float)(raster.center[i][0] - raster.viewport[0]);
                float right_plane = (float)(raster.viewport[2] - raster.center[i][0]);
                float top_plane = (float)(raster.viewport[3] - raster.center[i][1]);
                float bottom_plane = (float)(raster.center[i][1] - raster.viewport[1]);

                float hl = sqrtf(1.0f + left_plane * left_plane);
                float hr = sqrtf(1.0f + right_plane * right_plane);
                float ht = sqrtf(1.0f + top_plane * top_plane);
                float hb = sqrtf(1.0f + bottom_plane * bottom_plane);

                m2_plane *cp = raster.clip_plane[i];
                memset(cp, 0, sizeof(m2_plane) * 4);

                cp[0].normal.x = 1.0f / hl;
                cp[0].normal.pz = left_plane / hl;

                cp[1].normal.x = -1.0f / hr;
                cp[1].normal.pz = right_plane / hr;

                cp[2].normal.y = -1.0f / ht;
                cp[2].normal.pz = top_plane / ht;

                cp[3].normal.y = 1.0f / hb;
                cp[3].normal.pz = bottom_plane / hb;
            }

            raster.cur_command = 0;
        }
        break;

        case 0x04:  // texture / log data write
        {
            if (raster.command_index < 2) return;

            UINT32 *cb = raster.command_buffer;
            if (cb[1] > 0 && raster.command_index >= 3) {
                UINT32 address = cb[0];

                if (address & 0x800000) { RasterTexRAM[address & 0xffff] = cb[2]; geo_dirty |= 1; }
                else { RasterLogRAM[address & 0x7fff] = cb[2]; geo_dirty |= 2; }

                cb[0]++;
                cb[1]--;
                raster.command_index--;
            }

            if (cb[1] == 0) raster.cur_command = 0;
        }
        break;

        case 0x08:  // z-sort mode
            raster.z_adjust = raster.command_buffer[0] << 8;
            raster.cur_command = 0;
        break;

        default:    // nop and unknown commands
            raster.cur_command = 0;
        break;
    }
}

static geo_reader geo_object_reader(UINT32 address)
{
    geo_reader r;
    if (address & 0x01000000) { r.base = PolyRAM1; r.mask = 0x7fff; r.idx = address & 0x7fff; }
    else if (address & 0x00800000) { r.base = DrvPolyROM; r.mask = poly_mask; r.idx = address & poly_mask; }
    else { r.base = PolyRAM0; r.mask = 0x7fff; r.idx = address & 0x7fff; }
    return r;
}

static inline void read_point(geo_reader &in, m2_vert *point)
{
    point->x = in.nextf();
    point->y = in.nextf();
    point->pz = in.nextf();
}

static inline void push_point(const m2_vert &point)
{
    raster_push(f2u(point.x) >> 8);
    raster_push(f2u(point.y) >> 8);
    raster_push(f2u(point.pz) >> 8);
}

// top skater: a vertex with the lowest bit of x set goes through the second matrix (the skinned joints)
static inline void transform_vertex(m2_vert *point)
{
    transform_point(point, (geo_compact_now && (f2u(point->x) & 1)) ? geo.matrix2 : geo.matrix);
}

// one parser for the four modes: bit 0 = specular, bit 1 = the normals are computed
// compact data (top skater's command 11): with computed normals, only the points follow the attribute
static void geo_parse_polygons(geo_reader &in, UINT32 count)
{
    INT32 specular_on = geo.mode & 1;
    INT32 calc_normals = geo.mode & 2;
    m2_vert point, normal, p0, p1, p2, p3;

    memset(&normal, 0, sizeof(normal));
    memset(&p3, 0, sizeof(p3));

    read_point(in, &point);
    transform_vertex(&point);
    p0 = point;
    apply_focus(&point);
    push_point(point);

    read_point(in, &point);
    transform_vertex(&point);
    p1 = point;
    apply_focus(&point);
    push_point(point);

    for (UINT32 i = 0; i < count; i++)
    {
        UINT32 attr = in.next();

        raster_push(attr & 0x0003ffff);

        if (calc_normals) {
            if ((attr & 3) == 0) break;
            if (!geo_compact_now) in.idx += 3;  // the normal is not used
        } else {
            read_point(in, &normal);
            transform_vector(&normal, geo.matrix);
            if ((attr & 3) == 0) break;
        }

        read_point(in, &point);
        transform_vertex(&point);

        if (calc_normals) {
            p2 = point;
            vector_cross3(&normal, &p0, &p1, &p2);
            normalize_vector(&normal);
        }

        float dotl = dot_product(normal, geo.light);
        float dotp = dot_product(normal, point);

        apply_focus(&point);

        INT32 face = (dotp >= 0) ? 0 : 0x100;   // rear

        m2_texparam *texparam = &geo.texture_parameters[(attr >> 18) & 0x1f];

        float luminance = ((dotl * dotp) < 0) ? 0 : fabsf(dotl);

        if (specular_on) {
            float specular = ((2 * dotl) * normal.pz) - geo.light.pz;
            if (specular < 0) specular = 0;
            if (texparam->specular_control == 0) specular = 0;
            if ((texparam->specular_control >> 1) != 0) specular *= specular;
            if ((texparam->specular_control >> 2) != 0) specular *= specular;
            if (((texparam->specular_control + 1) >> 3) != 0) specular *= specular;

            specular *= texparam->specular_scale;

            luminance = (luminance * texparam->diffuse) + texparam->ambient + specular;
        } else {
            luminance = (luminance * texparam->diffuse) + texparam->ambient;
        }

        INT32 luma = (INT32)clampf(luminance, 0.0f, 255.0f) + face;

        float distance = geo.coef_table[attr >> 27] * fabsf(dotp) * geo.lod;

        raster_push(luma << 15);
        raster_push(f2u(distance) >> 8);
        push_point(point);

        if (attr & 1) {
            read_point(in, &point);
            transform_vertex(&point);
            p3 = point;
            apply_focus(&point);
            push_point(point);
        } else {
            if (!(geo_compact_now && calc_normals)) in.idx += 3;
            p3 = p2;    // a triangle's P1(n) is P0(n)
        }

        if (calc_normals) {
            switch ((attr >> 8) & 3) {
                case 0:
                case 2: p0 = p2; p1 = p3; break;
                case 1: p1 = p2; break;
                case 3: p0 = p3; break;
            }
        }
    }

    raster_push(0);
}

static void geo_object_data(UINT32 opcode, UINT32 tpa, UINT32 tha, UINT32 oba, UINT32 obc)
{
    // top skater's program passes the center select (bits 6-7) to the rasterizer
    raster_push((opcode >> 23) | (geo_compact_now ? (opcode & 0xc0) : 0));
    raster_push(tpa);
    raster_push(tha);

    if (obc == 0) obc = 0xfffff;    // rolls over

    geo_reader obj = geo_object_reader(oba);
    geo_parse_polygons(obj, obc);
}

static UINT32 geo_poly_read(UINT32 address)
{
    if (address & 0x01000000) return PolyRAM1[address & 0x7fff];
    if (address & 0x00800000) return DrvPolyROM[address & poly_mask];
    return PolyRAM0[address & 0x7fff];
}

static void geo_mesh_reset()
{
    mesh->begin = mesh->current = 0x30100;
    mesh->texture_start = mesh->texture_begin = mesh->texture_next = mesh->texture_end = 0x80c000;
    mesh->mode = 0;
}

static void geo_mesh_mode(UINT32 mode)
{
    UINT32 previous = mesh->mode;
    mesh->mode = mode;
    if (!mode) {
        mesh->begin = 0x30100;
        mesh->texture_begin = mesh->texture_start;
    } else if (!previous) {
        mesh->texture_end = mesh->texture_next;
    }
}

// the object's coordinates, rotated, as a uv pair (s7.9 each)
static UINT32 geo_mesh_coordinates(UINT32 *address)
{
    float x = u2f(geo_poly_read((*address)++));
    float y = u2f(geo_poly_read((*address)++));
    float z = u2f(geo_poly_read((*address)++));
    float u = 1.0f - x * geo.matrix[0];
    float v = 1.0f + x * geo.matrix[1];
    u -= y * geo.matrix[3];
    v += y * geo.matrix[4];
    u -= z * geo.matrix[6];
    v += z * geo.matrix[7];
    return ((UINT32)(INT32)(u * 512.0f) << 16) | ((UINT32)(INT32)(v * 512.0f) & 0xffff);
}

static inline void geo_mesh_store(UINT32 uv)
{
    mesh->uv[mesh->current++ & 0x7fff] = uv;    // the sharc's 2-Mbit configuration mirrors this bank at 0x30000
}

static void geo_mesh_draw(UINT32 address, UINT32 header, UINT32 object, UINT32 count)
{
    UINT32 polygons = count ? count : 0xfffff;

    if (mesh->mode) {
        address += 6;
        for (UINT32 i = 0; i < polygons; ++i, address += 10) {
            UINT32 attr = geo_poly_read(address);
            if (!(attr & 3)) break;
            mesh->current += (attr & 1) ? 4 : 3;
        }
    } else {
        UINT32 first = geo_mesh_coordinates(&address);
        UINT32 second = geo_mesh_coordinates(&address);
        for (UINT32 i = 0; i < polygons; ++i) {
            UINT32 attr = geo_poly_read(address++);
            if (!(attr & 3)) break;
            address += 3;   // the face normal isn't used
            UINT32 third = geo_mesh_coordinates(&address);
            geo_mesh_store(second);
            geo_mesh_store(first);
            geo_mesh_store(third);
            if (attr & 1) {
                UINT32 fourth = geo_mesh_coordinates(&address);
                geo_mesh_store(fourth);
                if (!(attr & 0x100)) {
                    first = third;
                    second = fourth;
                } else if (!(attr & 0x200)) {
                    second = third;
                } else {
                    first = fourth;
                }
            } else {
                address += 3;   // padding for the unused fourth vertex
                if ((attr & 0x300) == 0x300) first = third;
                else second = third;
            }
        }
    }

    UINT32 tpa = mesh->texture_next;
    mesh->texture_next = mesh->texture_start + 2 * (mesh->current - 0x30100);
    geo_object_data(0x00800000, tpa, header, object, count);
}

static void geo_mesh_flush(UINT32 texture_start)
{
    UINT32 count = (mesh->texture_end - mesh->texture_begin) & ~1U;
    if (count) {
        raster_push(4);
        raster_push(mesh->texture_begin);
        raster_push(count);
        for (UINT32 i = 0; i < count; ++i) {
            UINT32 word = mesh->uv[(mesh->begin + i / 2) & 0x7fff];
            raster_push((UINT32)(INT32)(INT16)(word >> (16 * (i & 1))));
        }
    }
    mesh->begin = mesh->current = 0x30100;
    mesh->texture_start = mesh->texture_begin = texture_start;
    mesh->texture_next = mesh->texture_end = mesh->texture_start;
    mesh->mode = 0;
}

static void geo_parse_list(const UINT32 *buffer, UINT32 read_start)
{
    UINT32 idx = (read_start & 0x1ffff) / 4;
    UINT32 op_count = 0;
    INT32 end_code = 0;

    geo_reader in;
    in.base = buffer;
    in.mask = 0x7fff;

    raster_frame_start();

    while (!end_code && idx < 0x8000 && op_count++ < 0x8000)
    {
        UINT32 opcode = buffer[idx++];

        if (opcode & 0x80000000) {  // jump
            idx = (opcode & 0x1ffff) / 4;
            continue;
        }

        in.idx = idx;

        switch ((opcode >> 23) & 0x1f)
        {
            case 0x00:  // nop
                raster_push(opcode >> 23);
            break;

            case 0x01:  // object data
            case 0x11:
            {
                UINT32 tpa = in.next();
                UINT32 tha = in.next();
                UINT32 oba = in.next();
                UINT32 obc = in.next();
                geo_compact_now = geo_compact && ((opcode >> 23) & 0x1f) == 0x11;
                geo_object_data(opcode, tpa, tha, oba, obc);
                geo_compact_now = 0;
            }
            break;

            case 0x02:  // direct data
            case 0x12:
            {
                UINT32 tpa = in.next();
                UINT32 tha = in.next();

                raster_push((opcode >> 23) - 1);
                raster_push(tpa);
                raster_push(tha);

                for (INT32 i = 0; i < 6; i++) raster_push(in.next() >> 8);

                UINT32 attr;
                while (((attr = in.next()) & 3) != 0) {
                    raster_push(attr & 0x00ffffff);
                    raster_push(in.next() >> 8);    // luma
                    raster_push(in.next() >> 8);    // distance
                    for (INT32 i = 0; i < ((attr & 1) ? 6 : 3); i++) raster_push(in.next() >> 8);
                }

                raster_push(0);
            }
            break;

            case 0x03:  // window data
            case 0x13:
                raster_push(opcode >> 23);
                raster.cur_window++;
                for (INT32 i = 0; i < 6; i++) {
                    UINT32 y = in.next();
                    UINT32 x = (y & 0x0fff0000) >> 4;
                    raster_push(x | (y & 0xfff));
                }
            break;

            case 0x04:  // texture data write
            {
                raster_push(opcode >> 23);
                raster_push(in.next());
                UINT32 count = in.next();
                raster_push(count);
                for (UINT32 i = 0; i < count; i++) raster_push(in.next());
            }
            break;

            case 0x05:  // polygon data
            case 0x15:
            {
                UINT32 address = in.next();
                UINT32 *p = (address & 0x01000000) ? PolyRAM1 : PolyRAM0;
                geo_dirty |= (address & 0x01000000) ? 8 : 4;
                UINT32 count = in.next();
                for (UINT32 i = 0; i < count; i++) p[(address + i) & 0x7fff] = in.next();
            }
            break;

            case 0x06:  // texture parameters
            {
                UINT32 index = in.next() >> 2;
                UINT32 count = in.next();

                for (UINT32 i = 0; i < count; i++) {
                    UINT32 param = in.next();
                    m2_texparam *t = &geo.texture_parameters[index & 0x1f];
                    t->diffuse = (float)(param & 0xff);
                    t->ambient = (float)((param >> 8) & 0xff);
                    t->specular_control = (param >> 24) & 0xff;
                    t->specular_scale = (float)((param >> 16) & 0xff);

                    geo.coef_table[index & 0x1f] = in.nextf();

                    index = (index + 1) & 0x1f;
                }
            }
            break;

            case 0x07:  // mode
            case 0x17:
                geo.mode = in.next();
            break;

            case 0x08:  // z-sort mode
            case 0x18:
                raster_push(opcode >> 23);
                raster_push(in.next() >> 8);
            break;

            case 0x09:  // focal distance
            case 0x19:
                geo.focus.x = in.nextf();
                geo.focus.y = in.nextf();
            break;

            case 0x1a:
                if (geo_mesh) {
                    geo_mesh_mode(in.next());
                    break;
                }
            // fall through
            case 0x0a:  // light source vector
                geo.light.x = in.nextf();
                geo.light.y = in.nextf();
                geo.light.pz = in.nextf();
            break;

            case 0x1b:
                if (geo_compact) {
                    for (INT32 i = 0; i < 12; i++) geo.matrix2[i] = in.nextf();
                    break;
                }
                if (geo_mesh) {
                    UINT32 address = in.next();
                    UINT32 header = in.next();
                    UINT32 object = in.next();
                    UINT32 count = in.next();
                    geo_mesh_draw(address, header, object, count);
                    break;
                }
            // fall through
            case 0x0b:  // matrix
                for (INT32 i = 0; i < 12; i++) geo.matrix[i] = in.nextf();
            break;

            case 0x1c:
                if (geo_compact) {  // the second matrix takes the first's translation
                    for (INT32 i = 0; i < 3; i++) geo.matrix2[9 + i] = geo.matrix[9 + i];
                    break;
                }
                if (geo_mesh) {
                    geo_mesh_flush(in.next());
                    break;
                }
            // fall through
            case 0x0c:  // translation
                for (INT32 i = 0; i < 3; i++) geo.matrix[9 + i] = in.nextf();
            break;

            case 0x0d:  // data memory push (the dsp's ram, not emulated)
                in.idx += 2;
            break;

            case 0x0e:  // test: fifo pattern, then polygon rom checksums
            {
                in.idx += 32;
                UINT32 blocks = in.next();
                in.idx += blocks * 3;
            }
            break;

            case 0x0f:  // end
            case 0x1f:
                raster_push(0xff000000);
                end_code = 1;
            break;

            case 0x10:  // dummy
                in.idx++;
            break;

            case 0x14:  // log data write
            {
                raster_push(opcode >> 23);
                raster_push(in.next());
                UINT32 count = in.next();
                raster_push(count << 2);
                for (UINT32 i = 0; i < count; i++) {
                    UINT32 data = in.next();
                    raster_push(data & 0xff);
                    raster_push((data >> 8) & 0xff);
                    raster_push((data >> 16) & 0xff);
                    raster_push((data >> 24) & 0xff);
                }
            }
            break;

            case 0x16:  // lod
                geo.lod = in.nextf();
            break;

            case 0x1d:  // code upload (debug, not emulated)
            {
                in.idx++;
                UINT32 count = in.next();
                in.idx += count * 3;
            }
            break;

            case 0x1e:  // code jump (debug, not emulated)
                in.idx++;
            break;
        }

        idx = in.idx;
    }
}

static void list_select(INT32 n)
{
    poly_list = poly_lists[n].polys;
    poly_sorted_list = poly_lists[n].sorted;
}

static void list_store(INT32 n)
{
    m2_list *l = &poly_lists[n];
    l->count = poly_list_index;
    l->min_z = poly_min_z;
    l->max_z = poly_max_z;
    l->windows = raster.cur_window;
    l->serial = ++list_serial;

    // the drawing order, and the rows each polygon covers to skip it quickly in the other bands
    UINT32 c = 0;
    if (l->count) {
        for (INT32 window = l->windows; window >= 0; window--) {
            for (INT32 z = l->min_z; z <= l->max_z; z++) {
                for (m2_poly *poly = l->sorted[z]; poly != NULL; poly = poly->next) {
                    if (poly->window != window) continue;
                    float y0 = 1e30f, y1 = -1e30f;
                    for (INT32 i = 0; i < poly->num_vertices; i++) {
                        float y = (384 - poly->center[1]) - (poly->v[i].y / (poly->v[i].pz + FLT_MIN));
                        if (y < y0) y0 = y;
                        if (y > y1) y1 = y;
                    }
                    poly->ymin = y0;
                    poly->ymax = y1;
                    l->order[c++] = poly;
                }
            }
        }
    }
    l->count = c;
}

static void list_clear(INT32 n)
{
    poly_lists[n].count = 0;
    poly_lists[n].serial = ++list_serial;
}

static void snap_take(geo_snap *d, UINT32 dirty)
{
    if (dirty & 1) memcpy(d->tex, RasterTexRAM, 0x20000);
    if (dirty & 2) memcpy(d->log, RasterLogRAM, 0x8000);
    if (dirty & 4) memcpy(d->poly0, PolyRAM0, 0x20000);
    if (dirty & 8) memcpy(d->poly1, PolyRAM1, 0x20000);
    d->raster = raster;
    d->geo = geo;
    if (geo_mesh) memcpy(d->mesh, mesh, sizeof(m2_geo_mesh));
}

static void snap_copy(geo_snap *d, const geo_snap *src)
{
    memcpy(d->tex, src->tex, 0x20000);
    memcpy(d->log, src->log, 0x8000);
    memcpy(d->poly0, src->poly0, 0x20000);
    memcpy(d->poly1, src->poly1, 0x20000);
    d->raster = src->raster;
    d->geo = src->geo;
    if (geo_mesh) memcpy(d->mesh, src->mesh, sizeof(m2_geo_mesh));
}

// exchanges the live state with a snapshot's, to parse a list on it
static void snap_swap_live(geo_snap *d)
{
    UINT16 *t = RasterTexRAM; RasterTexRAM = d->tex; d->tex = t;
    UINT8 *l = RasterLogRAM; RasterLogRAM = d->log; d->log = l;
    UINT32 *p = PolyRAM0; PolyRAM0 = d->poly0; d->poly0 = p;
    p = PolyRAM1; PolyRAM1 = d->poly1; d->poly1 = p;
    m2_geo_mesh *m = mesh; mesh = d->mesh; d->mesh = m;
    m2_raster r = raster; raster = d->raster; d->raster = r;
    m2_geo g = geo; geo = d->geo; d->geo = g;
}

// parses snapshot n's list on d's state (the state before it), leaving the state after it in d
static void snap_parse(INT32 n, geo_snap *d)
{
    UINT32 dirty = geo_dirty;

    snap_swap_live(d);
    list_select(n);
    geo_parse_list(snaps[n].buffer, snaps[n].read_start);
    list_store(n);
    snap_swap_live(d);

    list_ok[n] = 1;
    geo_dirty = dirty;
}

static void geo_pipeline_reset()
{
    for (INT32 i = 0; i < 3; i++) {
        snap_take(&snaps[i], 0xf);
        memcpy(snaps[i].buffer, DrvBufferRAM, 0x20000);
        snaps[i].read_start = geo_read_start;
        snaps[i].z_clip = master_z_clip;
        snaps[i].ok = 1;
        snaps[i].buf_ok = 1;
        snap_dirty[i] = 0;
        list_clear(i);
        list_ok[i] = 1;
        list_hist[i] = 0;
    }
    snap_cur = 0;
    snap_count = 0;
    geo_dirty = 0;
    live_lost = 0;
}

// after a state load: the state after the last list, from the one before it
static void geo_rebuild_live()
{
    geo_snap *c = &snaps[snap_cur];

    live_lost = 0;

    memcpy(RasterTexRAM, c->tex, 0x20000);
    memcpy(RasterLogRAM, c->log, 0x8000);
    memcpy(PolyRAM0, c->poly0, 0x20000);
    memcpy(PolyRAM1, c->poly1, 0x20000);
    raster = c->raster;
    geo = c->geo;
    if (geo_mesh) memcpy(mesh, c->mesh, sizeof(m2_geo_mesh));

    geo_dirty = 0;
    if (snap_count) {
        list_select(snap_cur);
        geo_parse_list(c->buffer, c->read_start);
        list_store(snap_cur);
        list_ok[snap_cur] = 1;
    }
    snap_dirty[0] = geo_dirty;
    snap_dirty[1] = snap_dirty[2] = 0xf;
}

// after a state load: the state before the middle list, from the oldest's (gives the oldest list)
static void geo_rebuild_mid()
{
    INT32 m = (snap_cur + 2) % 3;
    INT32 o = (snap_cur + 1) % 3;

    if (!snaps[o].ok || (snap_count == 3 && !snaps[o].buf_ok)) return;  // not in the state (runahead, netplay)

    snap_copy(&snaps[m], &snaps[o]);
    if (snap_count == 3) snap_parse(o, &snaps[m]);
    snaps[m].raster.master_z_clip = snaps[m].z_clip;
    snaps[m].ok = 1;
}

static void geo_parse()
{
    if (live_lost) geo_rebuild_live();
    if (!snaps[(snap_cur + 2) % 3].ok) geo_rebuild_mid();

    raster.master_z_clip = master_z_clip;

    // the oldest's list isn't shown anymore
    INT32 n = (snap_cur + 1) % 3;
    geo_snap *d = &snaps[n];
    snap_take(d, d->ok ? (snap_dirty[0] | snap_dirty[1] | snap_dirty[2]) : 0xf);
    d->ok = d->buf_ok = 1;
    memcpy(d->buffer, DrvBufferRAM, 0x20000);
    d->read_start = geo_read_start;
    d->z_clip = master_z_clip;
    snap_cur = n;
    if (snap_count < 3) snap_count++;

    geo_dirty = 0;
    list_select(n);
    geo_parse_list(DrvBufferRAM, geo_read_start);
    list_store(n);
    list_ok[n] = 1;
    list_hist[0] = n;

    snap_dirty[2] = snap_dirty[1];
    snap_dirty[1] = snap_dirty[0];
    snap_dirty[0] = geo_dirty;

    poly_count_reg = poly_list_index;
}

static inline UINT32 rgb_out(UINT32 r, UINT32 g, UINT32 b)
{
    return (r << 16) | (g << 8) | b;
}

static void draw_scanline_solid(INT32 y, const m2_extent &extent, const m2_extra &object)
{
    UINT32 *p = Frame3D + y * nScreenWidth;
    UINT8 *fill = Fill3D + y * nScreenWidth;

    UINT32 color = R3DPal[object.colorbase];
    UINT8 luma = object.luma >> 2;

    UINT32 tr = gamma_table[R3DXlat[(0x0000 / 2) + (((color >>  0) & 0x1f) << 8) + luma] & 0xff];
    UINT32 tg = gamma_table[R3DXlat[(0x4000 / 2) + (((color >>  5) & 0x1f) << 8) + luma] & 0xff];
    UINT32 tb = gamma_table[R3DXlat[(0x8000 / 2) + (((color >> 10) & 0x1f) << 8) + luma] & 0xff];
    UINT32 c = rgb_out(tr, tg, tb);

    INT32 x = extent.startx;
    INT32 dx = object.checker ? 2 : 1;
    if (object.checker && !((x ^ y) & 1)) x++;

    for ( ; x < extent.stopx; x += dx) {
        if (fill[x] == 0) {
            p[x] = c;
            fill[x] = 0xff;
        }
    }
}

static inline UINT32 LERP(UINT32 x, UINT32 y, UINT32 a)
{
    return (x + (((y - x) * a) >> 8)) & 0x00ff00ff;
}

static inline UINT32 get_texel(const m2_texlevel &l, UINT32 x, UINT32 y)
{
    UINT32 x2 = l.x + x;
    UINT32 y2 = l.y + y;
    if (x2 >= 1024) {
        // the sheets are 2048x1024, stored as 1024x2048
        x2 -= 1024;
        y2 ^= 1024;
    }
    UINT32 texel = l.sheet[(((y2 >> 1) << 8) + (x2 >> 2)) & 0x7ffff];

    return (texel >> (((x2 & 2) << 3) | ((~y & 1) << 3) | ((~x & 1) << 2))) & 0x0f;
}

template <INT32 Translucent>
static UINT32 fetch_bilinear_texel(const m2_extra &object, m2_texcache &c, INT32 miplevel, INT32 u, INT32 v)
{
    const m2_texlevel &l = (miplevel < 0) ? object.micro : object.level[miplevel];
    UINT32 tex_width = l.w;
    UINT32 tex_height = l.h;

    if (miplevel < 0) { // microtexture
        u <<= 1 << object.utexminlod;
        v <<= 1 << object.utexminlod;
    } else {
        u >>= miplevel;
        v >>= miplevel;
    }

    if (object.texmirrorx && (u & (tex_width << 8))) u = ~u;
    if (object.texmirrory && (v & (tex_height << 8))) v = ~v;

    // half a texel
    u -= 0x80;
    v -= 0x80;

    UINT32 ufrac = u & 0xff;
    UINT32 vfrac = v & 0xff;

    UINT32 u0 = (u >> 8) & (tex_width - 1);
    UINT32 u1 = (u0 + 1) & (tex_width - 1);
    UINT32 v0 = (v >> 8) & (tex_height - 1);
    UINT32 v1 = (v0 + 1) & (tex_height - 1);

    // without smooth wrapping, the edges are clamped
    if (!object.texwrapx && u1 == 0) {
        if (ufrac >= 0x80) { u0 = u1; u1++; ufrac = 0; }
        else { u1 = u0; u0--; ufrac = 0x100; }
    }

    if (!object.texwrapy && v1 == 0) {
        if (vfrac >= 0x80) { v0 = 0; v1++; vfrac = 0; }
        else { v1 = v0; v0--; vfrac = 0x100; }
    }

    UINT32 ku = u0 | (u1 << 16);
    UINT32 kv = v0 | (v1 << 16) | ((miplevel + 1) << 28);
    UINT32 tex00, tex01, tex10, tex11;

    if (c.ku == ku && c.kv == kv) {
        tex00 = c.t[0]; tex01 = c.t[1]; tex10 = c.t[2]; tex11 = c.t[3];
    } else {
        tex00 = get_texel(l, u0, v0) << 4;
        tex01 = get_texel(l, u1, v0) << 4;
        tex10 = get_texel(l, u0, v1) << 4;
        tex11 = get_texel(l, u1, v1) << 4;

        if (Translucent) {
            // alpha in the upper 16 bits; a transparent texel takes its neighbour's luma
            if (tex00 != 0xf0) tex00 |= 0x00800000;
            if (tex01 != 0xf0) tex01 |= 0x00800000;
            if (tex10 != 0xf0) tex10 |= 0x00800000;
            if (tex11 != 0xf0) tex11 |= 0x00800000;

            if (tex00 == 0x000000f0) tex00 = tex01 & 0xff;
            if (tex01 == 0x000000f0) tex01 = tex00 & 0xff;
            if (tex10 == 0x000000f0) tex10 = tex11 & 0xff;
            if (tex11 == 0x000000f0) tex11 = tex10 & 0xff;
        }

        c.ku = ku; c.kv = kv;
        c.t[0] = tex00; c.t[1] = tex01; c.t[2] = tex10; c.t[3] = tex11;
    }

    UINT32 tex0x = LERP(tex00, tex01, ufrac);
    UINT32 tex1x = LERP(tex10, tex11, ufrac);

    if (Translucent) {
        if (tex0x == 0x000000f0) tex0x = tex1x & 0xff;
        if (tex1x == 0x000000f0) tex1x = tex0x & 0xff;
    }

    return LERP(tex0x, tex1x, vfrac);
}

static inline INT32 fast_log2(float value)
{
    static const UINT8 s_log2_table[128] = {
          0,   2,   5,   8,  11,  14,  16,  19,  22,  25,  27,  30,  33,  35,  38,  40,
         43,  46,  48,  51,  53,  56,  58,  61,  63,  65,  68,  70,  73,  75,  77,  80,
         82,  84,  87,  89,  91,  93,  96,  98, 100, 102, 104, 106, 109, 111, 113, 115,
        117, 119, 121, 123, 125, 127, 129, 132, 134, 136, 138, 140, 141, 143, 145, 147,
        149, 151, 153, 155, 157, 159, 161, 162, 164, 166, 168, 170, 172, 173, 175, 177,
        179, 181, 182, 184, 186, 188, 189, 191, 193, 194, 196, 198, 200, 201, 203, 205,
        206, 208, 209, 211, 213, 214, 216, 218, 219, 221, 222, 224, 225, 227, 229, 230,
        232, 233, 235, 236, 238, 239, 241, 242, 244, 245, 247, 248, 250, 251, 253, 254
    };

    if (value < 0.0f) return 0;

    UINT32 ival = f2u(value) >> 16;
    INT32 e = (INT32)(ival >> 7) - 127;

    return (e << 8) | s_log2_table[ival & 127];
}

static inline INT32 count_leading_zeros(UINT32 v)
{
    INT32 n = 0;
    if (v == 0) return 32;
    while (!(v & 0x80000000)) { v <<= 1; n++; }
    return n;
}

template <INT32 Translucent>
static void draw_scanline_tex(INT32 y, const m2_extent &extent, const m2_extra &object)
{
    UINT32 *p = Frame3D + y * nScreenWidth;
    UINT8 *fill = Fill3D + y * nScreenWidth;

    float ooz = extent.start[0];
    float uoz = extent.start[1];
    float voz = extent.start[2];
    float dooz = extent.dpdx[0];
    float duoz = extent.dpdx[1];
    float dvoz = extent.dpdx[2];

    // mipmaps go down to 2x2
    INT32 max_level = 30 - count_leading_zeros((object.texwidth < object.texheight) ? object.texwidth : object.texheight);

    m2_texcache cache[3];   // level, level + 1, microtexture
    for (INT32 i = 0; i < 3; i++) cache[i].ku = cache[i].kv = ~0U;

    UINT32 colorbase = R3DPal[object.colorbase] & 0x7fff;

    const UINT16 *colortable_r = R3DXlat + (0x0000 / 2) + (((colorbase >>  0) & 0x1f) << 8);
    const UINT16 *colortable_g = R3DXlat + (0x4000 / 2) + (((colorbase >>  5) & 0x1f) << 8);
    const UINT16 *colortable_b = R3DXlat + (0x8000 / 2) + (((colorbase >> 10) & 0x1f) << 8);

    INT32 x = extent.startx;
    INT32 dx = 1;
    if (object.checker) {
        if (!((x ^ y) & 1)) {
            x++;
            ooz += dooz;
            uoz += duoz;
            voz += dvoz;
        }

        dx = 2;
        dooz *= 2.0f;
        duoz *= 2.0f;
        dvoz *= 2.0f;
    }

    for ( ; x < extent.stopx; x += dx, ooz += dooz, uoz += duoz, voz += dvoz)
    {
        if (fill[x]) continue;

        float z = 1.0f / ooz;

        INT32 mml = -object.texlod + fast_log2(z) - nHiresLodBias;
        INT32 level = mml >> 7;
        if (level < 0) level = 0;
        if (level > max_level) level = max_level;

        INT32 u = (INT32)(uoz * z * 256.0f);
        INT32 v = (INT32)(voz * z * 256.0f);

        UINT32 t = fetch_bilinear_texel<Translucent>(object, cache[0], level, u, v);

        if (mml > 0 && level < max_level) {
            UINT32 t2 = fetch_bilinear_texel<Translucent>(object, cache[1], level + 1, u, v);
            t = LERP(t, t2, (mml & 127) << 1);
        } else if (object.utex && mml < 0) {
            // microtexture, up to almost 50%
            UINT32 t2 = fetch_bilinear_texel<Translucent>(object, cache[2], -1, u, v);
            INT32 frac = -mml >> object.utexminlod;
            if (frac > 127) frac = 127;
            t = LERP(t, t2, frac);
        }

        if (Translucent) {
            if (t < 0x00400000) continue;   // alpha below 50%
            t &= 0xff;
        }

        // 8-bit filtered texel, 128-entry translator map
        UINT32 rgb = object.shade[t >> 1];
        if (rgb == ~0U) {
            UINT32 luma = ((UINT32)R3DLuma[object.lumabase + (t >> 1)] * object.luma) / 256;
            if (luma > 0x3f) luma = 0x3f;

            UINT32 tr = gamma_table[colortable_r[luma] & 0xff];
            UINT32 tg = gamma_table[colortable_g[luma] & 0xff];
            UINT32 tb = gamma_table[colortable_b[luma] & 0xff];
            rgb = object.shade[t >> 1] = rgb_out(tr, tg, tb);
        }

        p[x] = rgb;
        fill[x] = 0xff;
    }
}

static void draw_extent(INT32 renderer, INT32 y, const m2_extent &e, const m2_extra &object)
{
    if (e.startx >= e.stopx) return;

    switch (renderer) {
        case 0: draw_scanline_solid(y, e, object); break;
        case 1: break;  // translucent without texture draws nothing
        case 2: draw_scanline_tex<0>(y, e, object); break;
        case 3: draw_scanline_tex<1>(y, e, object); break;
    }
}

// rounds the midpoint towards negative infinity, like MAME's polygon manager
static inline INT32 round_coordinate(float value)
{
    if (value >= 2147483647.0f) return 0x7fffffff;
    float ipart = floorf(value);
    if (ipart < -2147483648.0f) return (INT32)0x80000000;
    float fpart = value - ipart;
    return (INT32)ipart + ((fpart > 0.5f) ? 1 : 0);
}

static void render_triangle(const m2_rect &clip, INT32 renderer, const m2_extra &object, const m2_vert *v1, const m2_vert *v2, const m2_vert *v3)
{
    const m2_vert *t;
    if (v2->y < v1->y) { t = v1; v1 = v2; v2 = t; }
    if (v3->y < v2->y) {
        t = v2; v2 = v3; v3 = t;
        if (v2->y < v1->y) { t = v1; v1 = v2; v2 = t; }
    }

    INT32 v1yclip = round_coordinate(v1->y);
    INT32 v3yclip = round_coordinate(v3->y);
    if (v1yclip < clip.miny) v1yclip = clip.miny;
    if (v3yclip > clip.maxy + 1) v3yclip = clip.maxy + 1;
    if (v3yclip - v1yclip <= 0) return;

    float dxdy_v1v2 = (v2->y == v1->y) ? 0.0f : (v2->x - v1->x) / (v2->y - v1->y);
    float dxdy_v1v3 = (v3->y == v1->y) ? 0.0f : (v3->x - v1->x) / (v3->y - v1->y);
    float dxdy_v2v3 = (v3->y == v2->y) ? 0.0f : (v3->x - v2->x) / (v3->y - v2->y);

    float param_start[3], param_dpdx[3], param_dpdy[3];
    {
        float a00 = v2->y - v3->y;
        float a01 = v3->x - v2->x;
        float a02 = v2->x*v3->y - v3->x*v2->y;
        float a10 = v3->y - v1->y;
        float a11 = v1->x - v3->x;
        float a12 = v3->x*v1->y - v1->x*v3->y;
        float a20 = v1->y - v2->y;
        float a21 = v2->x - v1->x;
        float a22 = v1->x*v2->y - v2->x*v1->y;
        float det = a02 + a12 + a22;

        if (fabsf(det) < 0.00001f) {
            for (INT32 i = 0; i < 3; i++) {
                param_dpdx[i] = 0.0f;
                param_dpdy[i] = 0.0f;
                param_start[i] = v1->p[i];
            }
        } else {
            float idet = 1.0f / det;
            for (INT32 i = 0; i < 3; i++) {
                param_dpdx[i]  = idet * (v1->p[i]*a00 + v2->p[i]*a10 + v3->p[i]*a20);
                param_dpdy[i]  = idet * (v1->p[i]*a01 + v2->p[i]*a11 + v3->p[i]*a21);
                param_start[i] = idet * (v1->p[i]*a02 + v2->p[i]*a12 + v3->p[i]*a22);
            }
        }
    }

    for (INT32 y = v1yclip; y < v3yclip; y++)
    {
        float fully = (float)y + 0.5f;
        float startx = v1->x + (fully - v1->y) * dxdy_v1v3;
        float stopx;
        if (fully < v2->y) stopx = v1->x + (fully - v1->y) * dxdy_v1v2;
        else stopx = v2->x + (fully - v2->y) * dxdy_v2v3;

        INT32 istartx = round_coordinate(startx);
        INT32 istopx = round_coordinate(stopx);
        if (istartx > istopx) { INT32 s = istartx; istartx = istopx; istopx = s; }

        if (istartx < clip.minx) istartx = clip.minx;
        if (istopx > clip.maxx + 1) istopx = clip.maxx + 1;
        if (istartx >= istopx) continue;

        m2_extent e;
        e.startx = istartx;
        e.stopx = istopx;
        float fullstartx = (float)istartx + 0.5f;
        for (INT32 i = 0; i < 3; i++) {
            e.start[i] = param_start[i] + fullstartx * param_dpdx[i] + fully * param_dpdy[i];
            e.dpdx[i] = param_dpdx[i];
        }

        draw_extent(renderer, y, e, object);
    }
}

static void render_polygon(const m2_rect &clip, INT32 renderer, const m2_extra &object, const m2_vert *v, INT32 num)
{
    float minx = v[0].x, maxx = v[0].x;
    INT32 minv = 0, maxv = 0;
    for (INT32 i = 1; i < num; i++) {
        if (v[i].y < v[minv].y) minv = i;
        else if (v[i].y > v[maxv].y) maxv = i;
        if (v[i].x < minx) minx = v[i].x;
        if (v[i].x > maxx) maxx = v[i].x;
    }

    INT32 minyclip = round_coordinate(v[minv].y);
    INT32 maxyclip = round_coordinate(v[maxv].y);
    if (minyclip < clip.miny) minyclip = clip.miny;
    if (maxyclip > clip.maxy + 1) maxyclip = clip.maxy + 1;
    if (maxyclip - minyclip <= 0) return;

    m2_edge fedgelist[8], bedgelist[8];
    memset(fedgelist, 0, sizeof(fedgelist));
    memset(bedgelist, 0, sizeof(bedgelist));

    m2_edge *edgeptr = fedgelist;
    for (INT32 curv = minv; curv != maxv; curv = (curv == num - 1) ? 0 : (curv + 1)) {
        edgeptr->v1 = &v[curv];
        edgeptr->v2 = &v[(curv == num - 1) ? 0 : (curv + 1)];
        if (edgeptr->v1->y == edgeptr->v2->y) continue; // horizontal

        float ooy = 1.0f / (edgeptr->v2->y - edgeptr->v1->y);
        edgeptr->dxdy = (edgeptr->v2->x - edgeptr->v1->x) * ooy;
        for (INT32 i = 0; i < 3; i++) edgeptr->dpdy[i] = (edgeptr->v2->p[i] - edgeptr->v1->p[i]) * ooy;
        ++edgeptr;
    }

    edgeptr = bedgelist;
    for (INT32 curv = minv; curv != maxv; curv = (curv == 0) ? (num - 1) : (curv - 1)) {
        edgeptr->v1 = &v[curv];
        edgeptr->v2 = &v[(curv == 0) ? (num - 1) : (curv - 1)];
        if (edgeptr->v1->y == edgeptr->v2->y) continue;

        float ooy = 1.0f / (edgeptr->v2->y - edgeptr->v1->y);
        edgeptr->dxdy = (edgeptr->v2->x - edgeptr->v1->x) * ooy;
        for (INT32 i = 0; i < 3; i++) edgeptr->dpdy[i] = (edgeptr->v2->p[i] - edgeptr->v1->p[i]) * ooy;
        ++edgeptr;
    }

    // a fully horizontal side leaves an edge unset: fall back to its vertices
    if (fedgelist[0].v1 == NULL || bedgelist[0].v1 == NULL) return;

    const m2_edge *ledge, *redge;
    if ((fedgelist[0].v1 == bedgelist[0].v1 && fedgelist[0].dxdy < bedgelist[0].dxdy) ||
        (fedgelist[0].v1 != bedgelist[0].v1 && fedgelist[0].v1->x < bedgelist[0].v1->x)) {
        ledge = fedgelist;
        redge = bedgelist;
    } else {
        ledge = bedgelist;
        redge = fedgelist;
    }

    for (INT32 y = minyclip; y < maxyclip; y++)
    {
        float fully = (float)y + 0.5f;
        while (fully > ledge->v2->y && fully < v[maxv].y) ++ledge;
        while (fully > redge->v2->y && fully < v[maxv].y) ++redge;
        float startx = ledge->v1->x + (fully - ledge->v1->y) * ledge->dxdy;
        float stopx = redge->v1->x + (fully - redge->v1->y) * redge->dxdy;

        INT32 istartx = round_coordinate(startx);
        INT32 istopx = round_coordinate(stopx);
        if (istartx > istopx) { INT32 s = istartx; istartx = istopx; istopx = s; }

        if (istartx < clip.minx) istartx = clip.minx;
        if (istopx > clip.maxx + 1) istopx = clip.maxx + 1;

        if (istartx >= istopx) continue;

        m2_extent e;
        float ldy = fully - ledge->v1->y;
        float rdy = fully - redge->v1->y;
        float oox = 1.0f / (stopx - startx);

        for (INT32 i = 0; i < 3; i++) {
            float lparam = ledge->v1->p[i] + ldy * ledge->dpdy[i];
            float rparam = redge->v1->p[i] + rdy * redge->dpdy[i];
            float dpdx = (rparam - lparam) * oox;

            e.start[i] = lparam + ((float)istartx + 0.5f - startx) * dpdx;
            e.dpdx[i] = dpdx;
        }

        e.startx = istartx;
        e.stopx = istopx;

        draw_extent(renderer, y, e, object);
    }
}

static void render_one(const m2_poly *poly, INT32 band_y1, INT32 band_y2)
{
    m2_vert v[8];
    INT32 num = poly->num_vertices;

    m2_rect vp;
    vp.minx = poly->viewport[0] + r3d.xoffs;
    vp.maxx = poly->viewport[2] + r3d.xoffs;
    vp.miny = (384 - poly->viewport[3]) + r3d.yoffs;
    vp.maxy = (384 - poly->viewport[1]) + r3d.yoffs;
    if (vp.minx < 0) vp.minx = 0;
    if (vp.maxx > SCREEN_W - 1) vp.maxx = SCREEN_W - 1;
    if (vp.miny < 0) vp.miny = 0;
    if (vp.maxy > SCREEN_H - 1) vp.maxy = SCREEN_H - 1;
    if (vp.minx > vp.maxx || vp.miny > vp.maxy) return;

    if (nHiresMode) {
        // the native pixels of the viewport, whole
        vp.minx = (INT32)ceilf(vp.minx * fHiresScaleX);
        vp.maxx = (INT32)ceilf((vp.maxx + 1) * fHiresScaleX) - 1;
        vp.miny = (INT32)ceilf(vp.miny * fHiresScaleY);
        vp.maxy = (INT32)ceilf((vp.maxy + 1) * fHiresScaleY) - 1;
        if (vp.maxx > nScreenWidth - 1) vp.maxx = nScreenWidth - 1;
        if (vp.maxy > nScreenHeight - 1) vp.maxy = nScreenHeight - 1;
    }
    if (vp.miny < band_y1) vp.miny = band_y1;
    if (vp.maxy > band_y2 - 1) vp.maxy = band_y2 - 1;
    if (vp.miny > vp.maxy) return;

    // project
    for (INT32 i = 0; i < num; i++) {
        v[i] = poly->v[i];
        v[i].x = r3d.crtc_x + poly->center[0] + (poly->v[i].x / (poly->v[i].pz + FLT_MIN));
        v[i].y = ((384 - poly->center[1]) + r3d.crtc_y) - (poly->v[i].y / (poly->v[i].pz + FLT_MIN));
        if (nHiresMode) {
            v[i].x *= fHiresScaleX;
            v[i].y *= fHiresScaleY;
        }
    }

    m2_extra extra;
    memset(&extra, 0, sizeof(extra));

    // bit 14 = textured, bit 13 = translucent
    INT32 renderer = (poly->texheader[0] >> 13) & 3;

    extra.checker = (poly->texheader[0] >> 15) & 1;
    extra.lumabase = (poly->texheader[1] & 0xff) << 7;
    extra.colorbase = (poly->texheader[3] >> 6) & 0x3ff;
    extra.luma = poly->luma;
    extra.texlod = poly->texlod;

    if (renderer & 2)
    {
        extra.texmirrorx = (poly->texheader[0] >> 8) & 1;
        extra.texmirrory = (poly->texheader[0] >> 9) & 1;

        // mirroring disables the smooth wrapping
        extra.texwrapx = (poly->texheader[0] >> 6) & 1 & ~extra.texmirrorx;
        extra.texwrapy = (poly->texheader[0] >> 7) & 1 & ~extra.texmirrory;

        extra.texsheet[0] = (poly->texheader[2] & 0x1000) ? DrvTexRAM[1] : DrvTexRAM[0];
        extra.texsheet[1] = (poly->texheader[2] & 0x1000) ? DrvTexRAM[0] : DrvTexRAM[1];
        extra.texwidth = 32 << ((poly->texheader[0] >> 0) & 0x7);
        extra.texheight = 32 << ((poly->texheader[0] >> 3) & 0x7);
        extra.texx = 32 * ((poly->texheader[2] >> 0) & 0x3f);
        extra.texy = 32 * ((poly->texheader[2] >> 6) & 0x1f);

        extra.utex = (poly->texheader[0] >> 12) & 1;
        extra.utexminlod = (poly->texheader[0] >> 10) & 3;
        extra.utexx = ((poly->texheader[2] >> 13) & 1) * 128;
        extra.utexy = ((poly->texheader[2] >> 14) & 3) * 128;

        INT32 max_level = 30 - count_leading_zeros((extra.texwidth < extra.texheight) ? extra.texwidth : extra.texheight);
        for (INT32 l = 0; l <= max_level; l++) {
            m2_texlevel &tl = extra.level[l];
            tl.sheet = extra.texsheet[l & 1];
            tl.x = ((extra.texx - 2048) >> l) & 2047;
            tl.y = ((extra.texy - 1024) >> l) & 1023;
            tl.w = extra.texwidth >> l;
            tl.h = extra.texheight >> l;
        }
        memset(extra.shade, 0xff, sizeof(extra.shade));

        extra.micro.sheet = extra.texsheet[1];
        extra.micro.x = extra.utexx;
        extra.micro.y = extra.utexy;
        extra.micro.w = 128;
        extra.micro.h = 128;

        for (INT32 i = 0; i < num; i++) {
            v[i].pz = 1.0f / (v[i].pz + FLT_MIN);
            v[i].pu = v[i].pu * v[i].pz * (1.0f / 8.0f);
            v[i].pv = v[i].pv * v[i].pz * (1.0f / 8.0f);
        }
    }

    if (num == 3) render_triangle(vp, renderer, extra, &v[0], &v[1], &v[2]);
    else render_polygon(vp, renderer, extra, v, num);
}

static void render_take()
{
    INT32 n;
    while ((n = thready_fetch_add(&render_next, 1)) < nRenderParts) RenderJob(n);
}

static void render_threads_init()
{
    nM2Workers = thready_cpu_count() - 1;
    if (nM2Workers > M2_MAX_PARTS - 1) nM2Workers = M2_MAX_PARTS - 1;
    if (nM2Workers < 0) nM2Workers = 0;

    for (INT32 i = 0; i < nM2Workers; i++) {
        M2Workers[i].init(render_take);
        if (!M2Workers[i].is_threaded()) {
            nM2Workers = i;
            break;
        }
    }
    render_busy = 0;
}

static void render_start(void (*job)(INT32 part), INT32 parts)
{
    RenderJob = job;
    nRenderParts = parts;
    render_next = 0;

    for (INT32 i = 0; i < nM2Workers; i++) M2Workers[i].notify();
    render_busy = 1;
}

static void render_finish()
{
    if (!render_busy) return;

    render_take();
    for (INT32 i = 0; i < nM2Workers; i++) M2Workers[i].notify_wait();
    render_busy = 0;
}

static void render_run(void (*job)(INT32 part), INT32 parts)
{
    render_start(job, parts);
    render_finish();
}

static INT32 render_workers_free()
{
    return nM2Workers && !render_busy;
}

static void render_threads_exit()
{
    render_finish();
    for (INT32 i = 0; i < nM2Workers; i++) M2Workers[i].exit();
    nM2Workers = 0;
}

static inline void render_band(INT32 part, INT32 *y1, INT32 *y2)
{
    *y1 = nScreenHeight * part / nRenderParts;
    *y2 = nScreenHeight * (part + 1) / nRenderParts;
}

// list n for the screen, rebuilt if a state load lost it: 0 if the state didn't have it
static INT32 list_get(INT32 n)
{
    if (list_ok[n]) return 1;
    if (live_lost) geo_rebuild_live();
    if (!list_ok[n] && !snaps[n].ok) geo_rebuild_mid();
    if (list_ok[n]) return 1;
    if (!snaps[n].ok || !snaps[n].buf_ok) return 0;

    snap_copy(&snaps[3], &snaps[n]);
    snap_parse(n, &snaps[3]);
    return 1;
}

static void render_polygons_job(INT32 part)
{
    INT32 ys, ye;
    render_band(part, &ys, &ye);

    memset(Fill3D + ys * nScreenWidth, 0, (ye - ys) * nScreenWidth);

    const m2_list *l = draw_list;
    const float scale = nHiresMode ? fHiresScaleY : 1.0f;
    const float y1 = ys - 2.0f, y2 = ye + 2.0f;

    // the fill map keeps the first pixel drawn
    for (UINT32 i = 0; i < l->count; i++) {
        const m2_poly *poly = l->order[i];
        if ((poly->ymax + r3d.crtc_y) * scale < y1 || (poly->ymin + r3d.crtc_y) * scale > y2) continue;
        render_one(poly, ys, ye);
    }
}

// bands of about 8 rows
static INT32 render_polygons_parts()
{
    INT32 n = nScreenHeight / 8;
    return (n < 1) ? 1 : n;
}

// the list the screen shows this frame, or a newer one if a state load didn't have it
static INT32 draw_list_pick()
{
    INT32 n = list_hist[2];
    if (!list_get(n)) {
        n = list_hist[1];
        if (!list_get(n)) {
            n = list_hist[0];
            list_get(n);
        }
    }
    return n;
}

static void render_latch()
{
    r3d_regs r;
    r.crtc_x = crtc_xoffset;
    r.crtc_y = crtc_yoffset;
    r.xoffs = render_xoffs;
    r.yoffs = render_yoffs;

    if (memcmp(&r, &r3d, sizeof(r)) || memcmp(R3DPal, DrvPalRAM + 0x1000, 0x2000) || memcmp(R3DXlat, DrvColorXlat, 0xc000) || memcmp(R3DLuma, DrvLumaRAM, 0x8000)) {
        r3d = r;
        memcpy(R3DPal, DrvPalRAM + 0x1000, 0x2000);
        memcpy(R3DXlat, DrvColorXlat, 0xc000);
        memcpy(R3DLuma, DrvLumaRAM, 0x8000);
        render_gen++;
    }
}

// frame start: the workers draw the 3d the frame will show
static void render_kick()
{
    if (render_busy || nM2Workers == 0 || render_test_mode || !(nBurnLayer & 2)) return;

    // what the emulation could rebuild later
    if (live_lost) geo_rebuild_live();
    if (!snaps[(snap_cur + 2) % 3].ok) geo_rebuild_mid();

    INT32 n = draw_list_pick();
    if (frame3d_serial == poly_lists[n].serial && frame3d_gen == render_gen) return;    // already there

    draw_list = &poly_lists[n];
    async_serial = poly_lists[n].serial;
    async_gen = render_gen;
    render_start(render_polygons_job, render_polygons_parts());
}

#undef pz
#undef pu
#undef pv

// i960 memory handlers
static INT32 comm_frame_size()
{
    INT32 size = DrvCommRAM[0x12] | (DrvCommRAM[0x13] << 8);
    return (size > COMM_FRAME_MAX) ? COMM_FRAME_MAX : size;
}

static void comm_send(INT32 len)
{
    if (comm_q_count == COMM_QUEUE) return;
    comm_buf.len = len;
    memcpy(&comm_queue[(comm_q_rd + comm_q_count) % COMM_QUEUE], &comm_buf, sizeof(comm_frame));
    comm_q_count++;
}

static INT32 comm_receive()
{
    if (comm_q_count == 0) return 0;
    memcpy(&comm_buf, &comm_queue[comm_q_rd], sizeof(comm_frame));
    comm_q_rd = (comm_q_rd + 1) % COMM_QUEUE;
    comm_q_count--;
    return comm_buf.len;
}

static void comm_send_data()
{
    INT32 size = comm_frame_size();
    comm_buf.data[0] = comm_id;
    memcpy(comm_buf.data + 1, DrvCommRAM + 0x2000, size);
    comm_send(size + 1);
}

static void comm_receive_data()
{
    INT32 size = comm_frame_size();
    INT32 offset = 0x2000 | DrvCommRAM[0x14] | (DrvCommRAM[0x15] << 8);

    while (comm_receive()) {
        UINT8 id = comm_buf.data[0];
        if (id <= comm_count) {
            for (INT32 i = 0; i < size; i++) DrvCommRAM[(offset + i) & 0x3fff] = comm_buf.data[1 + i];
            comm_zfg ^= 1;
        } else if (id == 0xfc) {
            comm_timer = 0;     // vsync
        }
    }
}

static INT32 comm_is_master()
{
    return comm_fg == 1 || DrvCommRAM[1] == 1;
}

static void comm_tick()
{
    if (!comm_enable) return;

    if (comm_alive == 0) {
        DrvCommRAM[0] = 0x00;
        DrvCommRAM[2] = 0xff;
        DrvCommRAM[3] = 0xff;

        comm_zfg ^= 1;

        while (comm_receive()) {
            if (comm_buf.data[0] == 0xff && comm_is_master()) {
                comm_id = 1;    // the link id message went around the ring
                comm_count = comm_buf.data[1];
                comm_timer = 0;
            }
        }

        if (comm_is_master()) {
            if (comm_timer == 1) {
                comm_buf.data[0] = 0xff;
                comm_buf.data[1] = 0x01;
                comm_buf.data[2] = 0x00;
                comm_send(comm_frame_size() + 1);
            } else if (comm_timer == 0) {
                comm_buf.data[0] = 0xfe;
                comm_buf.data[1] = comm_count;
                comm_buf.data[2] = comm_count;
                comm_send(comm_frame_size() + 1);

                comm_alive = 1;
                DrvCommRAM[0] = 0x01;
                DrvCommRAM[2] = comm_id;
                DrvCommRAM[3] = comm_count;
            } else {
                comm_timer--;
            }
        }
    }

    if (comm_alive == 1) {
        comm_receive_data();
        comm_timer = 0;

        if (comm_is_master()) {
            comm_send_data();
            comm_buf.data[0] = 0xfc;
            comm_buf.data[1] = 0x01;
            comm_send(comm_frame_size() + 1);
        }

        comm_zfg_delay = 2;
    }
}

static void comm_reset()
{
    comm_cn = comm_fg = comm_zfg = 0;
    comm_enable = comm_alive = 0;
    comm_timer = comm_id = comm_count = comm_zfg_delay = 0;
    comm_q_rd = comm_q_count = 0;
}

static UINT8 comm_fg_read()
{
    if (comm_zfg_delay) {
        comm_zfg_delay--;
    } else if (comm_alive == 1) {
        comm_receive_data();
    }

    return comm_fg | (comm_zfg ? 0 : 0x80) | 0x7e;
}

static void comm_write(UINT32 address, UINT8 data)
{
    if (address & 2) {
        comm_fg = data & 1;
        return;
    }

    comm_cn = data & 1;

    if (!comm_cn) {
        comm_reset();
        return;
    }

    comm_enable = 1;
    comm_alive = 0;
    comm_id = comm_count = 0;
    comm_timer = 0xe8;      // 4 seconds
    comm_q_rd = comm_q_count = 0;

    memset(DrvCommRAM, 0, 0x4000);
    DrvCommRAM[0x01] = 0x02;
    DrvCommRAM[0x12] = 0x00;    // frame size 0xe00
    DrvCommRAM[0x13] = 0x0e;
    DrvCommRAM[0x14] = 0xc0;    // frame offset 0x1c0
    DrvCommRAM[0x15] = 0x01;

    comm_tick();
}

// the tile generator's sync registers position the 3d
static void crtc_sync_write(INT32 vertical, UINT16 data)
{
    if (vertical) {
        crtc_yoffset = 130 + (INT16)data;
        render_yoffs = crtc_yoffset;
    } else {
        crtc_xoffset = 84 + (INT16)data;
        render_xoffs = crtc_xoffset;
    }
}

// texture ram keeps 16 bits per dword, luma ram 8; the handlers see the 32-bit bus
static void texluma_write(UINT32 address, UINT32 data)
{
    if (address < 0x12800000) {
        render_gen++;
        INT32 bank = (address >> 22) & 1;
        UINT32 offset = (address & 0x1fffff) >> 2;  // mirrored every 2MB
        UINT32 *t = &DrvTexRAM[bank][offset >> 1];
        if (offset & 1) *t = (*t & 0x0000ffff) | ((data & 0xffff) << 16);
        else *t = (*t & 0xffff0000) | (data & 0xffff);
    } else {
        DrvLumaRAM[(address >> 2) & 0x7fff] = data;
    }
}

// model 2a's 315-5649 i/o: ports a-g, analog inputs
static UINT8 io5649_port_read(INT32 port)
{
    switch (port) {
        case 1: {   // in0, the eeprom in control mode
            UINT8 data = DrvInputs[0];
            if (airwlkrs_game) {
                // the start buttons of the selected pair
                UINT8 st = DrvJoy4[key_matrix * 2 + 0] | (DrvJoy4[key_matrix * 2 + 1] << 1);
                data = (data & 0xcf) | ((~st & 3) << 4);
            }
            if (ctrlmode) return 0xc0 | (EEPROMRead() << 5) | 0x10 | (data & 0x0f);
            return data;
        }
        case 2: return (airwlkrs_game && key_matrix) ? DrvInputs[3] : DrvInputs[1];
        case 3:
            if (airwlkrs_game) return key_matrix ? DrvInputs[4] : DrvInputs[2];
            // ski super g's drive board: ready while port e is cleared, then takes the inclining center
            if (ski_board) return (rchase2_cmd == 0) ? 0xce : 0xff;
            if (rchase2_seat) {
                // the seats' motion board acknowledges each command
                UINT8 data = 0xff;
                if (rchase2_cmd == 0xe0 || rchase2_cmd == 0x0e) data &= ~1;
                if (rchase2_cmd == 0xd0 || rchase2_cmd == 0x0d) data &= ~2;
                if (rchase2_cmd == 0xb0 || rchase2_cmd == 0x0b) data &= ~4;
                if (rchase2_cmd == 0x70 || rchase2_cmd == 0x07) data &= ~8;
                return data;
            }
            // the motion slider's power-on sequence (cf, then ce) is paced by the
            // commands it gets, then it answers cd: no motion
            // motor raid dx's drive board: ready, its wire test echoes
            if (motion_board == 2) return ((rchase2_cmd & 0xf0) == 0x10) ? (~(1 << (~rchase2_cmd & 7)) & 0xff) : 0xcd;
            if (motion_board) return (motion_cmds < 10) ? 0xcf : (motion_cmds < 20) ? 0xce : 0xcd;
            return DrvInputs[2];
        case 4: return (analog_layout == AN_POWSLED) ? DrvInputs[3] : 0xff; // power sled: the network check cancel
        case 6: return DrvDips[0];
    }
    return 0xff;
}

static void io5649_port_write(INT32 port, UINT8 data)
{
    switch (port) {
        case 0: // eeprom
            ctrlmode = data & 1;
            EEPROMWriteBit((data >> 5) & 1);
            EEPROMSetCSLine((data & 0x40) ? EEPROM_CLEAR_LINE : EEPROM_ASSERT_LINE);
            EEPROMSetClockLine((data & 0x80) ? EEPROM_ASSERT_LINE : EEPROM_CLEAR_LINE);
            break;

        case 4: // sega rally: force feedback board
            if (rchase2_seat || ski_board || motion_board == 2) rchase2_cmd = data;
            if (motion_board && motion_cmds < 20) motion_cmds++;
            break;

        case 5:
            if (airwlkrs_game) key_matrix = (data >> 7) & 1;
            break;
    }
}

// lightgun interface: 16-bit positions, then the off-screen flags
static UINT8 gun_read(INT32 offset)
{
    if (offset < 8) return gun_values[offset >> 1] >> ((offset & 1) * 8);
    if (offset == 8) return 0xfc | gun_offscreen;
    return 0xff;
}

static UINT8 io5649_read(INT32 offset)
{
    switch (offset) {
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06:
            if (io_config & (1 << offset)) return io5649_port_read(offset);
            return io_port[offset];

        case 0x0c: return gun_game ? gun_read((gun_mux < 8) ? gun_mux : 8) : 0xff;  // rs-422 channel 2

        case 0x0d: return 0x0c; // rs-422: receive buffers full, transmit buffers empty

        case 0x0f: {
            UINT8 data = (analog_layout || GUN_ANALOG) ? analog_values[io_analog] : 0xff;
            io_analog = (io_analog + 1) & 7;
            return data;
        }
    }
    return 0xff;
}

static void io5649_write(INT32 offset, UINT8 data)
{
    switch (offset) {
        case 0x00: case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06:
            io_port[offset] = data;
            io5649_port_write(offset, data);
            break;
        case 0x08: io_config = data; break;
        case 0x0a: gun_mux = data; break;
        case 0x0e: io_mode = data; break;
        case 0x0f: io_analog = data & 7; break;
    }
}

// 0x01c00000: 8-bit device on d0-d7 and d16-d23
static UINT8 io_read8(UINT32 o)
{
    if (board_2a) return (o < 0x10) ? io5649_read(o) : 0xff;
    return DrvDPRAM[o & 0x7ff];
}

static void io_write8(UINT32 o, UINT8 data)
{
    if (board_2a) {
        if (o < 0x10) io5649_write(o, data);
        return;
    }
    DrvDPRAM[o & 0x7ff] = data;
}

static void prot_0229_reset()
{
    memset(&p229, 0, sizeof(p229));
    p229.output = 0xffff;
    p229.dummy = 1;
}

static UINT16 prot_0229_decipher(UINT16 c)
{
    static const UINT8 routing[4] = { 3, 2, 0, 1 };
    static const UINT8 sboxes[4][8] = {
        { 6, 0, 5, 4, 7, 2, 1, 3 }, { 5, 6, 1, 3, 7, 0, 4, 2 },
        { 2, 6, 0, 1, 3, 4, 7, 5 }, { 6, 5, 7, 4, 1, 3, 0, 2 }
    };
    static const UINT8 affine_mask[4] = { 0x12, 0x11, 0x04, 0x1a };
    static const UINT8 output_bits[4][3] = { { 0, 1, 7 }, { 2, 5, 9 }, { 4, 10, 13 }, { 6, 11, 15 } };
    static const UINT8 affine_bits[4] = { 3, 8, 12, 14 };

#define X(b) ((c >> (b)) & 1)
    UINT8 lanes[4] = {
        (UINT8)((X(5) ^ X(12)) | ((X(7) ^ X(9)) << 1) | (X(14) << 2)),
        (UINT8)(X(6) | (X(8) << 1) | (X(15) << 2)),
        (UINT8)((X(1) ^ X(8)) | (X(7) << 1) | (X(12) << 2)),
        (UINT8)(X(3) | (X(4) << 1) | (X(10) << 2))
    };
    UINT8 affine = X(0) | ((X(0) ^ X(2)) << 1) | ((X(11) ^ X(14)) << 2) | ((X(4) ^ X(13)) << 3) | 16;
#undef X

    UINT16 result = 0;
    for (INT32 group = 0; group < 4; group++) {
        UINT8 value = sboxes[group][lanes[routing[group]]];
        for (INT32 bit = 0; bit < 3; bit++)
            result |= ((value >> bit) & 1) << output_bits[group][bit];

        UINT8 parity = affine & affine_mask[group];
        parity ^= parity >> 4;
        parity ^= parity >> 2;
        parity ^= parity >> 1;
        result |= (parity & 1) << affine_bits[group];
    }
    return result;
}

static UINT8 prot_0229_decompress_byte()
{
    if (p229.abort || p229.tree_words != 24 || p229.dictionary_bytes != 256) return 0xff;

    UINT16 code = 0;
    for (UINT32 length = 1; length <= 12; length++) {
        if (!p229.bits) {
            UINT32 o = (p229.source & 0x3fff) * 2;  // a 32KB window of the i960's little-endian ram
            p229.word = prot_0229_decipher(DrvProtRAM[o] | (DrvProtRAM[o + 1] << 8));
            p229.source = (p229.source + 1) & 0x007fffff;
            p229.bits = 16;
        }
        code = (code << 1) | ((p229.word >> --p229.bits) & 1);

        for (UINT32 entry = 0; entry < 24; entry += 2) {
            if (((p229.tree[entry] >> 8) & 0xff) != length) continue;

            UINT16 first = p229.tree[entry + 1] >> (12 - length);
            UINT16 limit = 1 << length;
            for (UINT32 next = entry + 2; next < 24; next += 2) {
                if (p229.tree[next + 1] != p229.tree[entry + 1]) {
                    limit = p229.tree[next + 1] >> (12 - length);
                    break;
                }
            }

            if (code >= first && code < limit) {
                UINT32 index = (p229.tree[entry] & 0xff) + code - first;
                if (index < 256) return p229.dictionary[index];
            }
        }
    }

    p229.abort = 1;     // bad tables or data
    return 0xff;
}

static void prot_0229_table_write(INT32 offset, UINT16 data)
{
    if (!(offset & 1)) {
        p229.upload_dictionary = (data >> 7) & 1;
        if (p229.upload_dictionary) p229.dictionary_bytes = 0;
        else p229.tree_words = 0;
    } else if (p229.upload_dictionary) {
        if (p229.dictionary_bytes < 256) {
            p229.dictionary[p229.dictionary_bytes++] = data >> 8;
            p229.dictionary[p229.dictionary_bytes++] = data & 0xff;
        }
    } else if (p229.tree_words < 24) {
        p229.tree[p229.tree_words++] = data;
    }
}

static UINT16 prot_0229_data_read()
{
    if (p229.dummy) {
        p229.dummy = 0;
        return 0;
    }
    p229.output = prot_0229_decompress_byte() << 8;
    p229.output |= prot_0229_decompress_byte();
    return p229.output;
}

// 0x01d80000-0x01d87fff, the registers overlay the end of the ram
static INT32 prot_0229_read(UINT32 address, INT32 size, UINT32 *data)
{
    if ((address & 0xffff8000) != 0x01d80000) return 0;

    if ((address & ~3) == 0x01d87ff8) {
        if (size == 4) *data = prot_0229_data_read() | (prot_0229_data_read() << 16);
        else *data = prot_0229_data_read();
        return 1;
    }

    if ((address & ~3) == 0x01d8400c) {     // status, polled
        p229.status ^= 1;
        *data = p229.status ? 0xffff : 0xfff0;
        return 1;
    }

    UINT32 o = address & 0x7fff;
    *data = DrvProtRAM[o];
    if (size >= 2) *data |= DrvProtRAM[(o + 1) & 0x7fff] << 8;
    if (size == 4) *data |= (DrvProtRAM[(o + 2) & 0x7fff] << 16) | (DrvProtRAM[(o + 3) & 0x7fff] << 24);
    return 1;
}

static INT32 prot_0229_write(UINT32 address, UINT32 data, INT32 size)
{
    if ((address & 0xffff8000) != 0x01d80000) return 0;

    if ((address & ~3) == 0x01d87ff0) {     // source word address
        if (size == 4) p229.source = data;
        else if (address & 2) p229.source = (p229.source & 0xffff) | ((data & 0xffff) << 16);
        else p229.source = (p229.source & 0xffff0000) | (data & 0xffff);
        p229.source &= 0x007fffff;
        p229.word = 0;
        p229.bits = 0;
        p229.abort = 0;
        p229.dummy = 1;
        return 1;
    }

    if ((address & ~3) == 0x01d87ff4) {
        if (size == 4) {
            prot_0229_table_write(0, data & 0xffff);
            prot_0229_table_write(1, data >> 16);
        } else {
            prot_0229_table_write((address >> 1) & 1, data & 0xffff);
        }
        return 1;
    }

    UINT32 o = address & 0x7fff;
    DrvProtRAM[o] = data;
    if (size >= 2) DrvProtRAM[(o + 1) & 0x7fff] = data >> 8;
    if (size == 4) {
        DrvProtRAM[(o + 2) & 0x7fff] = data >> 16;
        DrvProtRAM[(o + 3) & 0x7fff] = data >> 24;
    }
    return 1;
}

static UINT16 prot_5881_source_read(UINT32 addr)
{
    UINT32 o = (addr * 2) & 0xfffe;
    return (DrvProtRAM[o] << 8) | DrvProtRAM[o + 1];    // a little endian word, swapped
}

static UINT16 prot_5881_reg_read(UINT32 offset)
{
    switch (offset & 0xfffe) {
        case 0x00: return sega_315_5881_ready_r();
        case 0x0e: return sega_315_5881_decrypt_le_r();
    }
    return 0;
}

static void prot_5881_reg_write(UINT32 offset, UINT16 data)
{
    switch (offset & 0xfffe) {
        case 0x08: sega_315_5881_addrlo_w(data); break;
        case 0x0a: sega_315_5881_addrhi_w(data); break;
        case 0x0c: sega_315_5881_subkey_le_w(data); break;
    }
}

static INT32 prot_5881_read(UINT32 address, INT32 size, UINT32 *data)
{
    if ((address & 0xffff0000) == 0x01d90000) {
        UINT32 o = address & 0xffff;
        if (size == 4) *data = prot_5881_reg_read(o) | (prot_5881_reg_read(o + 2) << 16);
        else *data = prot_5881_reg_read(o) >> ((size == 1) ? ((address & 1) * 8) : 0);
        return 1;
    }

    if ((address & 0xffff0000) != 0x01d80000) return 0;

    UINT32 o = address & 0xffff;
    *data = DrvProtRAM[o];
    if (size >= 2) *data |= DrvProtRAM[(o + 1) & 0xffff] << 8;
    if (size == 4) *data |= (DrvProtRAM[(o + 2) & 0xffff] << 16) | (DrvProtRAM[(o + 3) & 0xffff] << 24);
    return 1;
}

static INT32 prot_5881_write(UINT32 address, UINT32 data, INT32 size)
{
    if ((address & 0xffff0000) == 0x01d90000) {
        UINT32 o = address & 0xffff;
        if (size == 4) {
            prot_5881_reg_write(o, data & 0xffff);
            prot_5881_reg_write(o + 2, data >> 16);
        } else if (size == 2) {
            prot_5881_reg_write(o, data);
        }
        return 1;
    }

    if ((address & 0xffff0000) != 0x01d80000) return 0;

    UINT32 o = address & 0xffff;
    DrvProtRAM[o] = data;
    if (size >= 2) DrvProtRAM[(o + 1) & 0xffff] = data >> 8;
    if (size == 4) {
        DrvProtRAM[(o + 2) & 0xffff] = data >> 16;
        DrvProtRAM[(o + 3) & 0xffff] = data >> 24;
    }
    return 1;
}

// sharc external data space: fifos, the buffer ram, the copro data roms
static UINT32 sharc_data_read(UINT32 address)
{
    if (address >= 0x0400000 && address < 0x0c00000) return sharc_fifo_in_read();
    if (address >= 0x1400000 && address < 0x1c00000) return DrvBufferRAM[address & 0x7fff];
    if (address >= 0x1c00000 && address < 0x1e00000) return DrvCoproData[(address - 0x1c00000) & 0x1fffff];
    return 0;
}

static void sharc_data_write(UINT32 address, UINT32 data)
{
    if (address >= 0x0c00000 && address < 0x1400000) { sharc_fifo_out_write(data); return; }
    if (address >= 0x1400000 && address < 0x1c00000) { DrvBufferRAM[address & 0x7fff] = data; return; }
}

// tgpx4 external data space: the buffer ram, the copro data roms
static UINT32 tgpx4_data_read(UINT32 address)
{
    if (address >= 0x400000 && address < 0x800000) return DrvBufferRAM[address & 0x7fff];
    if (address >= 0x800000 && address < 0xa00000) return DrvCoproData[address & 0x1fffff];
    return 0;
}

static void tgpx4_data_write(UINT32 address, UINT32 data)
{
    if (address >= 0x400000 && address < 0x800000) DrvBufferRAM[address & 0x7fff] = data;
}

// 2b-crx: the usart on d0-d7 of two dwords, the luma ram on d0-d7 of each word
static UINT32 main_read_dword_2b(UINT32 address, INT32 *handled)
{
    *handled = 1;

    if (address == 0x00980014) return (coprocnt == 0) ? 0xffffffff : 0; // copro status

    if (board_2b && (address & 0xfffffff8) == 0x009c0000) {
        UINT8 r = M1UsartRead(0, (address >> 2) & 1);
        sound_ready_check();
        return r;
    }

    if ((address & 0xffff0000) == 0x11400000) {
        UINT32 o = (address & 0xffff) >> 1;
        return DrvLumaRAM[o] | (DrvLumaRAM[o + 1] << 16);
    }

    *handled = 0;
    return 0;
}

static INT32 main_write_2b(UINT32 address, UINT32 data, INT32 size)
{
    if (board_2b && (address & 0xfffff000) == 0x008c0000) {
        if (size == 4) {
            tgp_sync();
            sharcExternalIopWrite((address & 0xfff) >> 2, data);
        }
        return 1;
    }

    if (board_2b && (address & 0xfffffff8) == 0x009c0000) {
        if ((address & 3) == 0) usart_write((address >> 2) & 1, data & 0xff);
        return 1;
    }

    if ((address & 0xffc00000) == 0x11000000) { // texture ram, 1MB each
        UINT8 *p = (UINT8*)DrvTexRAM[(address >> 21) & 1] + (address & 0xfffff);
        if (size == 4) *(UINT32*)p = BURN_ENDIAN_SWAP_INT32(data);
        else if (size == 2) *(UINT16*)p = BURN_ENDIAN_SWAP_INT16(data);
        else *p = data;
        render_gen++;
        return 1;
    }

    if ((address & 0xffff0000) == 0x11400000) {
        UINT32 o = (address & 0xffff) >> 1;
        if (size == 4) {
            DrvLumaRAM[o] = data;
            DrvLumaRAM[o + 1] = data >> 16;
        } else if ((address & 1) == 0) {
            DrvLumaRAM[o] = data;
        }
        return 1;
    }

    return 0;
}

static UINT32 main_read_dword(UINT32 address)
{
    if (maxx_prot && (address & 0xffff0000) == 0x00240000) return maxx_read(address, 4);
    if (gtx_prot && (address & 0xfff00000) == 0x02c00000) return gtx_read(address, 4);

    if (prot_5881) {
        UINT32 d;
        if (prot_5881_read(address, 4, &d)) return d;
    }
    if (prot_0229) {
        UINT32 d;
        if (prot_0229_read(address, 4, &d)) return d;
    }

    if (BOARD_2BC) {
        INT32 handled;
        UINT32 r = main_read_dword_2b(address, &handled);
        if (handled) return r;
    }

    if ((address & 0xffffc000) == 0x00800000) return geo_read(address);
    if ((address & 0xffffc000) == 0x00884000) return i960_fifo_pop();

    switch (address) {
        case 0x00980000:
            return coproctl;

        case 0x00980004:
            tgp_sync();
            return fifo_empty(&fifo_out) ? 1 : 0;

        case 0x0098000c: {
            i960ReadIsStable(); // changes at vblank only
            UINT8 fn = render_mode ? ((frame_number & 1) << 2) : ((frame_number & 2) << 1);
            return fn | (videocontrol & 3);
        }

        case 0x00e80000: return intreq;
        case 0x00e80004: return intena;

        case 0x00f00000: case 0x00f00004: case 0x00f00008: case 0x00f0000c:
            return timers_read((address >> 2) & 3);
    }

    if ((address & 0xffe00000) == 0x10000000)
        return (render_unk << 14) | (render_mode << 2) | (render_test_mode << 0);

    if ((address & 0xfffffff0) == 0x00980030) return 0; // tgp id

    if ((address & 0xffe00000) == 0x10400000) return poly_count_reg;

    if ((address & 0xfffeffff) == 0x01a04000) { // cn on d0-d7, fg on d16-d23
        return (comm_cn | 0xfe) | (comm_fg_read() << 16);
    }

    if ((address & 0xffffc000) == 0x01800000) {
        UINT32 o = (address & 0x3fff) >> 1;
        return DrvPalRAM[o] | (DrvPalRAM[o + 1] << 16);
    }

    if (address >= 0x01810000 && address < 0x0181c000) {
        UINT32 o = (address - 0x01810000) >> 1;
        return DrvColorXlat[o] | (DrvColorXlat[o + 1] << 16);
    }

    if ((address & 0xfffff000) == 0x01c00000) { // dpram / i/o, 8-bit on d0-d7 and d16-d23
        UINT32 o = (address & 0xfff) >> 1;
        return io_read8(o) | (io_read8(o + 1) << 16);
    }

    if ((address & 0xfffffffc) == 0x01c80000) { // usart (sound board link), d0-d7 and d16-d23
        UINT32 r = M1UsartRead(0, 0) | (M1UsartRead(0, 1) << 16);
        sound_ready_check();
        return r;
    }

    if (address >= 0x12800000 && address < 0x12820000) {
        return DrvLumaRAM[(address >> 2) & 0x7fff];
    }

    return 0;
}

static void main_write_dword(UINT32 address, UINT32 data)
{
    if (BOARD_2BC && main_write_2b(address, data, 4)) return;
    if (prot_0229 && prot_0229_write(address, data, 4)) return;
    if (prot_5881 && prot_5881_write(address, data, 4)) return;

    if ((address & 0xffffc000) == 0x00800000) { geo_write(address, data); return; }
    if ((address & 0xfffeffff) == 0x01a04000) {
        comm_write(0, data & 0xff);
        comm_write(2, (data >> 16) & 0xff);
        return;
    }
    if ((address & 0xffffc000) == 0x00804000) { geo_prg_write(data); return; }
    if ((address & 0xffffc000) == 0x00880000) { copro_function_port_write((address & 0x3fff) >> 2, data); return; }
    if ((address & 0xffffc000) == 0x00884000) { copro_fifo_write(data); return; }

    switch (address) {
        case 0x00980000: copro_ctl1_write(data); return;
        case 0x00980008: geo_ctl1_write(data); return;
        case 0x0098000c: videocontrol = data; return;
        case 0x00e80000: intreq &= data; irq_update(); return;
        case 0x00e80004: intena_pending = data; i960SetTimer(2, intena_update); return;
        case 0x00f00000: case 0x00f00004: case 0x00f00008: case 0x00f0000c:
            timers_write((address >> 2) & 3, data);
            return;
    }

    if ((address & 0xffe00000) == 0x10000000) {
        render_test_mode = data & 1;
        render_mode = (data >> 2) & 1;
        render_unk = (data >> 14) & 1;
        return;
    }

    if ((address & 0xffffc000) == 0x01800000) {
        UINT32 o = (address & 0x3fff) >> 1;
        DrvPalRAM[o] = data; DrvPalRAM[o + 1] = data >> 16;
        return;
    }

    if (address == 0x0181c000) { master_z_clip = data; return; }    // 0xff disables the z clip

    if ((address & 0xffeffffc) == 0x01040000) { crtc_sync_write(0, data); return; }
    if ((address & 0xffeffffc) == 0x01060000) { crtc_sync_write(1, data); return; }

    if (address >= 0x01810000 && address < 0x0181c000) {
        UINT32 o = (address - 0x01810000) >> 1;
        DrvColorXlat[o] = data; DrvColorXlat[o + 1] = data >> 16;
        return;
    }

    if ((address & 0xfffff000) == 0x01c00000) {
        UINT32 o = (address & 0xfff) >> 1;
        io_write8(o, data);
        io_write8(o + 1, data >> 16);
        return;
    }

    if ((address & 0xfffffffc) == 0x01c80000) {
        usart_write(0, data & 0xff);
        usart_write(1, (data >> 16) & 0xff);
        return;
    }

    if (is_charram(address)) {
        char_write_word((address & 0x7fffc) + 0, data & 0xffff);
        char_write_word((address & 0x7fffc) + 2, data >> 16);
        return;
    }
    if (is_tileram(address)) {
        tile_write_word((address & 0xfffc) + 0, data & 0xffff);
        tile_write_word((address & 0xfffc) + 2, data >> 16);
        return;
    }

    if (address >= 0x12000000 && address < 0x12820000) { texluma_write(address, data); return; }
}

static UINT16 main_read_word(UINT32 address)
{
    if (maxx_prot && (address & 0xffff0000) == 0x00240000) return maxx_read(address, 2);
    if (gtx_prot && (address & 0xfff00000) == 0x02c00000) return gtx_read(address, 2);

    if (prot_5881) {
        UINT32 d;
        if (prot_5881_read(address, 2, &d)) return d;
    }
    if (prot_0229) {
        UINT32 d;
        if (prot_0229_read(address, 2, &d)) return d;
    }

    if ((board_2b && (address & 0xfffffff8) == 0x009c0000) || (BOARD_2BC && (address & 0xffff0000) == 0x11400000)) {
        if ((address & 0xffff0000) == 0x11400000) return DrvLumaRAM[(address & 0xffff) >> 1];
        return (address & 2) ? 0 : main_read_dword(address & ~3);
    }

    if ((address & 0xfffefffd) == 0x01a04000) {
        return (address & 2) ? comm_fg_read() : (comm_cn | 0xfe);
    }

    if ((address & 0xfffff000) == 0x01c00000) return io_read8((address & 0xfff) >> 1);  // one access, the i/o has side effects

    if ((address & 0xfffffffc) == 0x01c80000) { // reading the data register acknowledges it
        UINT8 r = M1UsartRead(0, (address >> 1) & 1);
        sound_ready_check();
        return r;
    }

    UINT32 d = main_read_dword(address & ~3);
    return (address & 2) ? (d >> 16) : (d & 0xffff);
}

static UINT8 main_read_byte(UINT32 address)
{
    if (maxx_prot && (address & 0xffff0000) == 0x00240000) return maxx_read(address, 1);
    if (gtx_prot && (address & 0xfff00000) == 0x02c00000) return gtx_read(address, 1);

    if (prot_5881) {
        UINT32 d;
        if (prot_5881_read(address, 1, &d)) return d;
    }
    if (prot_0229) {
        UINT32 d;
        if (prot_0229_read(address, 1, &d)) return d;
    }

    if ((board_2b && (address & 0xfffffff8) == 0x009c0000) || (BOARD_2BC && (address & 0xffff0000) == 0x11400000)) {
        if (address & 1) return 0;
        if ((address & 0xffff0000) == 0x11400000) return DrvLumaRAM[(address & 0xffff) >> 1];
        return (address & 2) ? 0 : main_read_dword(address & ~3);
    }

    if ((address & 0xfffefffc) == 0x01a04000) {
        if (address & 1) return 0;
        return (address & 2) ? comm_fg_read() : (comm_cn | 0xfe);
    }

    if ((address & 0xfffff000) == 0x01c00000) return (address & 1) ? 0 : io_read8((address & 0xfff) >> 1);

    if ((address & 0xfffffffc) == 0x01c80000) {
        if (address & 1) return 0;
        UINT8 r = M1UsartRead(0, (address >> 1) & 1);
        sound_ready_check();
        return r;
    }

    UINT32 d = main_read_dword(address & ~3);
    return d >> ((address & 3) * 8);
}

static void main_write_word(UINT32 address, UINT16 data)
{
    if (BOARD_2BC && main_write_2b(address, data, 2)) return;
    if (prot_0229 && prot_0229_write(address, data, 2)) return;
    if (prot_5881 && prot_5881_write(address, data, 2)) return;

    // 32-bit devices: the handlers see the bus, the other lanes are zero
    if ((address >= 0x00800000 && address < 0x00888000) || (address & ~3) == 0x0181c000 || (address & 0xffe00000) == 0x10000000) {
        main_write_dword(address & ~3, (address & 2) ? (data << 16) : data);
        return;
    }
    if (address >= 0x12000000 && address < 0x12820000) {
        if (address >= 0x12800000 && (address & 2)) return; // luma ram is on d0-d7
        texluma_write(address & ~3, (address & 2) ? (data << 16) : data);
        return;
    }
    if ((address & 0xfffefffd) == 0x01a04000) { comm_write(address, data & 0xff); return; }
    if ((address & 0xffffc000) == 0x01800000) {
        UINT32 o = (address & 0x3fff) >> 1;
        DrvPalRAM[o] = data;
        return;
    }
    if ((address & 0xffeffffe) == 0x01040000) { crtc_sync_write(0, data); return; }
    if ((address & 0xffeffffe) == 0x01060000) { crtc_sync_write(1, data); return; }
    if (address >= 0x01810000 && address < 0x0181c000) {
        DrvColorXlat[(address - 0x01810000) >> 1] = data;
        return;
    }
    if ((address & 0xfffff000) == 0x01c00000) {
        io_write8((address & 0xfff) >> 1, data);
        return;
    }
    if ((address & 0xfffffffc) == 0x01c80000) {
        usart_write((address >> 1) & 1, data & 0xff);
        return;
    }
    if (is_charram(address)) {
        char_write_word(address & 0x7fffe, data);
        return;
    }
    if (is_tileram(address)) {
        tile_write_word(address & 0xfffe, data);
        return;
    }
    if (address == 0x0098000c) { videocontrol = (videocontrol & 0xffff0000) | data; return; }
}

static void main_write_byte(UINT32 address, UINT8 data)
{
    if (BOARD_2BC && main_write_2b(address, data, 1)) return;
    if (prot_0229 && prot_0229_write(address, data, 1)) return;
    if (prot_5881 && prot_5881_write(address, data, 1)) return;

    if ((address >= 0x00800000 && address < 0x00888000) || (address & ~3) == 0x0181c000 || (address & 0xffe00000) == 0x10000000) {
        main_write_dword(address & ~3, data << ((address & 3) * 8));
        return;
    }
    if (address >= 0x12000000 && address < 0x12820000) {
        if (address >= 0x12800000 && (address & 3)) return;
        texluma_write(address & ~3, data << ((address & 3) * 8));
        return;
    }
    if ((address & 0xfffefffd) == 0x01a04000) { comm_write(address, data); return; }
    if ((address & 0xffffc000) == 0x01800000 || (address >= 0x01810000 && address < 0x0181c000)) {
        UINT16 *ram = (address < 0x01810000) ? DrvPalRAM : DrvColorXlat;
        UINT32 o = ((address < 0x01810000) ? (address & 0x3fff) : (address - 0x01810000)) >> 1;
        ram[o] = (address & 1) ? ((ram[o] & 0x00ff) | (data << 8)) : ((ram[o] & 0xff00) | data);
        return;
    }
    if ((address & 0xfffff000) == 0x01c00000) {
        if (!(address & 1)) io_write8((address & 0xfff) >> 1, data);
        return;
    }
    if ((address & 0xfffffffc) == 0x01c80000) {
        if (!(address & 1)) usart_write((address >> 1) & 1, data);
        return;
    }
    if (is_charram(address)) {
        UINT32 o = address & 0x7fffe;
        UINT16 w = BURN_ENDIAN_SWAP_INT16(*(UINT16*)(DrvCharRAM + o));
        if (address & 1) w = (w & 0x00ff) | (data << 8);
        else w = (w & 0xff00) | data;
        char_write_word(o, w);
        return;
    }
    if (is_tileram(address)) {
        UINT32 o = address & 0xfffe;
        UINT16 w = BURN_ENDIAN_SWAP_INT16(*(UINT16*)(DrvTileRAM + o));
        if (address & 1) w = (w & 0x00ff) | (data << 8);
        else w = (w & 0xff00) | data;
        tile_write_word(o, w);
        return;
    }
}

static INT32 MemIndex()
{
    UINT8 *Next; Next = AllMem;

    DrvMainROM      = Next; Next += 0x0200000;
    DrvDataROM      = Next; Next += 0x2000000;
    DrvCoproData    = (UINT32*)Next; Next += 0x0800000;
    DrvPolyROM      = (UINT32*)Next; Next += poly_size;
    DrvTexROM       = (UINT16*)Next; Next += 0x1000000;
    DrvTgpTables    = (UINT32*)Next; Next += 0x0040000;
    DrvSndROM       = Next; Next += 0x00c0000;
    DrvPCMROM[0]    = Next; Next += 0x0400000;
    DrvPCMROM[1]    = Next; Next += 0x0400000;
    DrvDriveROM     = Next; Next += 0x0010000;
    DrvIOROM        = Next; Next += 0x0010000;
    DrvScspROM      = Next; Next += 0x0080000;
    DrvScspSamples  = Next; Next += 0x0800000;
    if (has_dsb) {
        DrvDSBROM   = Next; Next += 0x0020000;
        DrvDSBMPEG  = Next; Next += 0x1000000;
    }

    DrvBackupRAM    = Next; Next += 0x0004000;  // saved as nvram

    AllRam          = Next;

    DrvWorkRAM      = Next; Next += 0x0100000;
    DrvMainRAM2     = Next; Next += 0x0040000;
    DrvBufferRAM    = (UINT32*)Next; Next += 0x0020000;
    DrvCtrlRAM      = Next; Next += 0x0001000;
    DrvTileRAM      = Next; Next += 0x0010000;
    DrvCharRAM      = Next; Next += 0x0080000;
    DrvPalRAM       = (UINT16*)Next; Next += 0x0004000;
    DrvColorXlat    = (UINT16*)Next; Next += 0x000c000;
    DrvDPRAM        = Next; Next += 0x0000800;
    DrvCommRAM      = Next; Next += 0x0004000;
    DrvTexRAM[0]    = (UINT32*)Next; Next += 0x0200000;
    DrvTexRAM[1]    = (UINT32*)Next; Next += 0x0200000;
    DrvLumaRAM      = Next; Next += 0x0008000;
    DrvTgpProgram   = (UINT32*)Next; Next += 0x0001000 * sizeof(UINT32);
    if (board_2c) {
        DrvTgpx4Program = (UINT64*)Next; Next += 0x0001000 * sizeof(UINT64);
    }
    DrvSndRAM       = Next; Next += 0x0010000;
    DrvIORAM        = Next; Next += 0x0002000;
    if (board_2a) {
        DrvScspRAM  = Next; Next += 0x0080000;
    }
    if (has_dsb) {
        DrvDSBRAM   = Next; Next += (has_dsb == 2) ? 0x0020000 : 0x0008000;
    }

    RamEnd          = Next;

    if (has_fb) {
        DrvFbRAM    = (UINT16*)Next; Next += 0x100000;
    }

    R3DPal          = (UINT16*)Next; Next += 0x0002000;
    R3DXlat         = (UINT16*)Next; Next += 0x000c000;
    R3DLuma         = Next; Next += 0x0008000;

    BackDraw        = (UINT16*)Next; Next += SCREEN_W * SCREEN_H * sizeof(UINT16);
    FrontDraw       = (UINT16*)Next; Next += SCREEN_W * SCREEN_H * sizeof(UINT16);
    FrontCover      = Next; Next += SCREEN_W * SCREEN_H;

    MemEnd          = Next;

    return 0;
}

static INT32 DrvDoReset(INT32 clear_mem)
{
    tile_lines_done = 0;

    if (clear_mem) {
        memset(AllRam, 0, RamEnd - AllRam);
        if (has_fb) memset(DrvFbRAM, 0, 0x100000);
        memset(RasterTexRAM, 0, 0x20000);
        memset(RasterLogRAM, 0, 0x8000);
        memset(PolyRAM0, 0, 0x20000);
        memset(PolyRAM1, 0, 0x20000);
    }

    // the geometrizer reads sane defaults from its buffer
    for (INT32 i = 0; i < 0x20000 / 4; i++) DrvBufferRAM[i] = 0x07800f0f;

    intreq = intena = intena_pending = 0;
    coproctl = coprocnt = 0;
    geoctl = geocnt = 0;
    geo_write_start = geo_read_start = 0;
    ctrlmode = 0;
    usart_ticks_done = 0;
    comm_reset();
    gear_sel = (analog_layout == AN_DESERT) ? 0 : 1;

    memset(&raster, 0, sizeof(raster));
    memset(&geo, 0, sizeof(geo));
    if (geo_mesh) geo_mesh_reset();
    if (prot_0229) {
        memset(DrvProtRAM, 0, 0x8000);
        prot_0229_reset();
    }
    if (prot_5881) {
        memset(DrvProtRAM, 0, 0x10000);
        sega_315_5881_reset();
    }
    crtc_xoffset = crtc_yoffset = 0;
    render_xoffs = 90;
    render_yoffs = -8;
    raster_frame_start();
    master_z_clip = 0;
    geo_pipeline_reset();
    render_latch();
    render_gen++;
    gear_prev = 0;
    if (analog_layout == AN_DESERT) BurnTrackballReadReset();
    gun_mux = 0;
    rchase2_cmd = 0;
    key_matrix = 0;
    maxx_state = 0;
    gtx_state = 0;
    motion_cmds = 0;
    poly_count_reg = 0;
    vblank_count = 0;
    videocontrol = 0;
    render_mode = render_test_mode = render_unk = 0;
    frame_number = 0;

    for (INT32 i = 0; i < 4; i++) {
        timer_val[i] = 0xfffff;
        timer_orig[i] = 0;
        timer_start[i] = 0;
        timer_run[i] = 0;
    }

    memset(&fifo_in, 0, sizeof(fifo_in));
    memset(&fifo_out, 0, sizeof(fifo_out));
    tgp_wait_in = tgp_wait_out = 0;
    tgp_lead = 0;
    tgp_bank = 0;
    tgp_sincos_base = tgp_inv_base = tgp_isqrt_base = 0;
    memset(tgp_atan_base, 0, sizeof(tgp_atan_base));

    i960Open(0);
    i960Reset();
    i960Close();

    tgp_halted = 1;     // held in halt until it has code
    if (!BOARD_2BC) {
        mb86233Open(0);
        mb86233Reset();
        mb86233SetHalt(1);
        mb86233Close();
    }

    if (board_2b) {
        sharcReset();
        sharc_flags_update();
    }

    if (board_2c) {
        mb86235Reset();
        mb86235SetHalt(1);
    }

    M1UsartReset(0);
    M1UsartReset(1);

    if (has_dsb) {
        M1UsartReset(M1_USART_DSB);
        if (has_dsb == 2) {
            SekOpen(1);
            SekReset();
            SekClose();
        } else {
            ZetOpen(0);
            ZetReset();
            ZetClose();
        }
        DsbReset();
    }

    if (board_2a) {
        scsp_board_reset();
        if (m1snd_2a) M1AudioReset();
        memset(io_port, 0xff, sizeof(io_port));
        io_config = 0xff;   // all inputs
        io_mode = 0;
        io_analog = 0;
    } else {
        M1AudioReset();

        ZetOpen(0);
        ZetReset();
        ZetClose();
        M1IOReset();
    }

    EEPROMReset();

    if (clear_mem) sega_315_5292_reset();
    sega_315_5292_invalidate();

    irq_update();

    return 0;
}

static INT32 DrvLoadRoms()
{
    struct BurnRomInfo ri;
    char *name;
    INT32 pair_offs[32];
    INT32 pair_half[32];
    INT32 seq_offs[32];
    INT32 data_pair_base[32];   // for each 1MB of the data roms, the pair loaded there (size 0: none)
    INT32 data_pair_size[32];
    memset(data_pair_size, 0, sizeof(data_pair_size));

    memset(pair_offs, 0, sizeof(pair_offs));
    memset(pair_half, 0, sizeof(pair_half));
    memset(seq_offs, 0, sizeof(seq_offs));

    memset(DrvTexROM, tex_fill, 0x1000000);
    if (poly_fill) memset(DrvPolyROM, poly_fill, poly_size);

    INT32 gtx_bank_count = 0;

    for (INT32 i = 0; !BurnDrvGetRomName(&name, i, 0); i++)
    {
        BurnDrvGetRomInfo(&ri, i);
        INT32 type = ri.nType & 0x1f;
        UINT8 *dst = NULL;
        INT32 step = 0;

        switch (type) {
            case ROM_I960:  dst = DrvMainROM; break;
            case ROM_DATA:  dst = DrvDataROM; break;
            case ROM_COPRO: dst = (UINT8*)DrvCoproData; break;
            case ROM_POLY:  dst = (UINT8*)DrvPolyROM; break;
            case ROM_TEX:   dst = (UINT8*)DrvTexROM; step = 0x800000; break;    // the second pair goes to the upper half
            case ROM_TGP:   dst = (UINT8*)DrvTgpTables; break;
        }

        if (dst) {
            if ((ri.nType & 0x80) && pair_half[type] == 0) pair_offs[type] = ((ri.nType >> 8) & 0xff) << 18;
            if (type == ROM_DATA && pair_half[type] == 0) {
                INT32 first = pair_offs[type] >> 20, n = (ri.nLen * 2 + 0xfffff) >> 20;
                for (INT32 c = first; c < first + n && c < 32; c++) {
                    data_pair_base[c] = pair_offs[type];
                    data_pair_size[c] = ri.nLen * 2;
                }
            }
            if (BurnLoadRomExt(dst + pair_offs[type] + pair_half[type] * 2, i, 4, LD_GROUP(2))) return 1;
            if (pair_half[type]) pair_offs[type] += step ? step : ri.nLen * 2;
            pair_half[type] ^= 1;
            continue;
        }

        switch (type) {
            case ROM_M1SND:     dst = DrvSndROM; break;
            case ROM_MPCM0:     dst = DrvPCMROM[0]; break;
            case ROM_MPCM1:     dst = DrvPCMROM[1]; break;
            case ROM_DRIVE:     dst = DrvDriveROM; break;
            case ROM_SCSP:      dst = DrvScspROM; break;
            case ROM_SAMPLES:   dst = DrvScspSamples; break;
            case ROM_DSBPRG:    dst = DrvDSBROM; break;
            case ROM_DSBMPEG:   dst = DrvDSBMPEG; break;
        }

        if (dst) {
            if (BurnLoadRom(dst + seq_offs[type], i, 1)) return 1;
            seq_offs[type] += (type == ROM_MPCM0 || type == ROM_MPCM1) ? 0x200000 : ri.nLen;    // 2MB slots
        }

        if (type == ROM_EEPROM) {
            if (BurnLoadRom(eeprom_default, i, 1)) return 1;
            has_eeprom_default = 1;
        }

        if (type == ROM_GTX) {
            if (DrvGtxROM == NULL) {
                DrvGtxROM = (UINT8*)BurnMalloc(0x300000);
                memset(DrvGtxROM, 0xff, 0x300000);
            }
            // the upper word of each dword, a bank every 1MB
            UINT8 *tmp = (UINT8*)BurnMalloc(ri.nLen);
            if (BurnLoadRom(tmp, i, 1)) { BurnFree(tmp); return 1; }
            UINT8 *bank = DrvGtxROM + gtx_bank_count * 0x100000;
            for (UINT32 k = 0; k < ri.nLen / 2; k++) {
                bank[k * 4 + 2] = tmp[k * 2 + 0];
                bank[k * 4 + 3] = tmp[k * 2 + 1];
            }
            BurnFree(tmp);
            gtx_bank_count++;
        }

        if (type == ROM_BACKUP) {
            if (BurnLoadRom(DrvBackupRAM, i, 1)) return 1;
        }
    }
    if (has_dsb && seq_offs[ROM_DSBMPEG]) {
        for (INT32 i = seq_offs[ROM_DSBMPEG]; i < 0x1000000; i += seq_offs[ROM_DSBMPEG])
            memcpy(DrvDSBMPEG + i, DrvDSBMPEG, (0x1000000 - i < seq_offs[ROM_DSBMPEG]) ? (0x1000000 - i) : seq_offs[ROM_DSBMPEG]);
    }

    if (samples_mirror) memcpy(DrvScspSamples + 0x400000, DrvScspSamples, 0x400000);

    if (data_mirror == 2) {
        // the pair below an unloaded area repeats over it
        INT32 base = -1, size = 0;
        for (INT32 c = 0; c < 32; c++) {
            if (data_pair_size[c]) {
                base = data_pair_base[c];
                size = data_pair_size[c];
            } else if (base >= 0) {
                memcpy(DrvDataROM + (c << 20), DrvDataROM + base + ((c << 20) - base) % size, 0x100000);
            }
        }
    } else if (data_mirror && (pair_offs[ROM_DATA] & 0x3fffff)) {
        INT32 base = pair_offs[ROM_DATA] - 0x100000;
        INT32 end = (pair_offs[ROM_DATA] + 0xffffff) & ~0xffffff;
        for (INT32 i = pair_offs[ROM_DATA]; i < end; i += 0x100000) memcpy(DrvDataROM + i, DrvDataROM + base, 0x100000);
    }

    // the polygon roms wrap at their size
    {
        UINT32 size = 0x100000;
        while (size < (UINT32)pair_offs[ROM_POLY] && size < (UINT32)poly_size) size <<= 1;
        poly_mask = (size / 4) - 1;

        if (poly_mirror) {
            for (UINT32 i = pair_offs[ROM_POLY]; i < size; i += poly_mirror)
                memcpy((UINT8*)DrvPolyROM + i, (UINT8*)DrvPolyROM + pair_offs[ROM_POLY] - poly_mirror, poly_mirror);
        }
    }

    {
        INT32 end = tex_size_hi ? 0x800000 : 0x1000000;
        for (INT32 i = tex_size; i < end; i += tex_size) memcpy((UINT8*)DrvTexROM + i, DrvTexROM, tex_size);
        for (INT32 i = 0x800000 + tex_size_hi; tex_size_hi && i < 0x1000000; i += tex_size_hi) memcpy((UINT8*)DrvTexROM + i, (UINT8*)DrvTexROM + 0x800000, tex_size_hi);
    }

    if (!board_2a) {
        if (BurnLoadRom(DrvIOROM, 0x80 + 2, 1)) return 1;   // model1io epr-14869c, model1io2 epr-17181
    }

    // 32-bit tables / roms are read as host dwords
    for (INT32 i = 0; i < 0x800000 / 4; i++) DrvCoproData[i] = BURN_ENDIAN_SWAP_INT32(DrvCoproData[i]);
    for (INT32 i = 0; i < 0x40000 / 4; i++) DrvTgpTables[i] = BURN_ENDIAN_SWAP_INT32(DrvTgpTables[i]);

    return 0;
}

// model 2a sound board: 68000 + scsp
static void scsp_irq_cb(INT32 level, INT32 state)
{
    SekSetIRQLine(level, state);
}

static void scsp_midi_out_cb(UINT8 data)
{
    if (m1snd_2a) return;   // the replies come from the model 1 board
    M1UsartReceive(0, data);
    sound_ready_check();
}

static void usart_to_scsp(UINT8 data)
{
    INT32 active = SekGetActive();
    if (active != 0) {
        if (active >= 0) SekClose();
        SekOpen(0);
    }
    SCSPMidiIn(data);
    if (active != 0) {
        SekClose();
        if (active >= 0) SekOpen(active);
    }
    if (m1snd_2a) M1UsartReceive(M1_USART_SOUND, data);
    if (has_dsb) M1UsartReceive(M1_USART_DSB, data);
}

static INT32 scsp_total_cycles()
{
    return SekTotalCycles();
}

static void scsp_bank_set(UINT8 data)
{
    scsp_bank = data;
    // 4MB and 2MB windows on the samples
    SekMapMemory(DrvScspSamples + 0x200000, 0xa00000, 0xdfffff, MAP_ROM);
    SekMapMemory(DrvScspSamples + 0x600000, 0xe00000, 0xffffff, MAP_ROM);
}

static UINT16 __fastcall scsp_board_read_word(UINT32 address)
{
    if ((address & 0xfff000) == 0x100000) return SCSPRead(address & 0xfff, 0xffff);
    return 0xffff;
}

static UINT8 __fastcall scsp_board_read_byte(UINT32 address)
{
    if ((address & 0xfff000) == 0x100000) {
        UINT16 d = SCSPRead(address & 0xffe, (address & 1) ? 0x00ff : 0xff00);
        return (address & 1) ? d : (d >> 8);
    }
    return 0xff;
}

static void __fastcall scsp_board_write_word(UINT32 address, UINT16 data)
{
    if ((address & 0xfff000) == 0x100000) { SCSPWrite(address & 0xfff, data, 0xffff); return; }
    if ((address & 0xfffffe) == 0x400000) { scsp_bank_set(data); return; }
}

static void __fastcall scsp_board_write_byte(UINT32 address, UINT8 data)
{
    if ((address & 0xfff000) == 0x100000) {
        if (address & 1) SCSPWrite(address & 0xffe, data, 0x00ff);
        else SCSPWrite(address & 0xffe, data << 8, 0xff00);
        return;
    }
    if ((address & 0xfffffe) == 0x400000) { scsp_bank_set(data); return; }
}

static void scsp_board_init()
{
    SekInit(0, 0x68000);
    SekOpen(0);
    SekMapMemory(DrvScspRAM,        0x000000, 0x07ffff, MAP_RAM);
    SekMapMemory(DrvScspROM,        0x600000, 0x67ffff, MAP_ROM);
    SekMapMemory(DrvScspSamples,    0x800000, 0x9fffff, MAP_ROM);
    SekSetReadWordHandler(0,        scsp_board_read_word);
    SekSetReadByteHandler(0,        scsp_board_read_byte);
    SekSetWriteWordHandler(0,       scsp_board_write_word);
    SekSetWriteByteHandler(0,       scsp_board_write_byte);
    scsp_bank_set(0);
    SekClose();

    SCSPInit(SCSP_CLOCK, DrvScspRAM, 0x80000, scsp_irq_cb, scsp_midi_out_cb, scsp_total_cycles, SCSP_CPU_CLOCK);
    M1UsartSetMainTxHook(usart_to_scsp);

    if (has_dsb == 1) DsbInit(0, DrvDSBROM, DrvDSBRAM, DrvDSBMPEG);
    if (has_dsb == 2) Dsb2Init(1, DrvDSBROM, DrvDSBRAM, DrvDSBMPEG);
}

static void scsp_board_reset()
{
    memcpy(DrvScspRAM, DrvScspROM, 16); // the 68000's vectors

    SekOpen(0);
    scsp_bank_set(0);
    SekReset();
    SCSPReset();
    SekClose();
}

// output pixel [d, d+1) covers native [d/scale, (d+1)/scale): its first native pixel and how much of it
static void hires_filter_map(INT32 *map, UINT16 *weight, INT32 dst_len, INT32 src_len)
{
    double scale = (double)dst_len / src_len;

    for (INT32 d = 0; d < dst_len; d++) {
        INT32 s = (INT32)(d / scale);
        if (s > src_len - 1) s = src_len - 1;
        double w = (s + 1) * scale - d;
        INT32 wi = (INT32)(w * 256.0 + 0.5);
        if (wi > 256 || s == src_len - 1) wi = 256;
        if (wi < 1) wi = 1;
        map[d] = s;
        weight[d] = wi;
    }
}

static void set_sound_volumes()
{
    const sound_volume *v = NULL;

    for (INT32 i = 0; sound_volumes[i].name && !v; i++)
        if (!strcmp(sound_volumes[i].name, BurnDrvGetTextA(DRV_NAME))) v = &sound_volumes[i];

    for (INT32 i = 0; sound_volumes[i].name && !v && BurnDrvGetTextA(DRV_PARENT); i++)
        if (!strcmp(sound_volumes[i].name, BurnDrvGetTextA(DRV_PARENT))) v = &sound_volumes[i];

    if (v == NULL) return;

    if (board_2a) SCSPSetRoute(v->scsp);
    if (!board_2a || m1snd_2a) M1AudioSetRoute(M1AUDIO_ROUTE_ALL, v->m1snd);
    if (has_dsb) DsbSetRoute(v->dsb);
}

static INT32 DrvInit()
{
    BurnSetRefreshRate(REFRESH_RATE);
    // the "Resolution" dip is read only here, when the game starts
    nHiresMode = DrvDips[3] & 7;
    if (nHiresMode > 4) nHiresMode = 0;
    bHiresSharp = nHiresMode && !(DrvDips[3] & 8);

    poly_size = board_2a ? 0x2000000 : 0x1000000;

    BurnAllocMemIndex();

    for (INT32 i = 0; i < 3; i++) {
        poly_lists[i].polys = (m2_poly*)BurnMalloc(MAX_POLYGONS * sizeof(m2_poly));
        poly_lists[i].sorted = (m2_poly**)BurnMalloc(0x10000 * sizeof(m2_poly*));
        poly_lists[i].order = (m2_poly**)BurnMalloc(MAX_POLYGONS * sizeof(m2_poly*));
    }
    list_select(0);
    {
        // the live geometrizer rams (texture points and headers, log table, polygon rams) and the snapshots'
        const INT32 len = 0x20000 + 0x8000 + 0x20000 + 0x20000 + 0x20000;
        UINT8 *p = GeoPool = (UINT8*)BurnMalloc(5 * len);
        m2_geo_mesh *m = MeshPool = geo_mesh ? (m2_geo_mesh*)BurnMalloc(5 * sizeof(m2_geo_mesh)) : NULL;
        RasterTexRAM = (UINT16*)p; p += 0x20000;
        RasterLogRAM = p; p += 0x8000;
        PolyRAM0 = (UINT32*)p; p += 0x20000;
        PolyRAM1 = (UINT32*)p; p += 0x20000;
        p += 0x20000;
        mesh = m;
        for (INT32 i = 0; i < 4; i++) {
            snaps[i].tex = (UINT16*)p; p += 0x20000;
            snaps[i].log = p; p += 0x8000;
            snaps[i].poly0 = (UINT32*)p; p += 0x20000;
            snaps[i].poly1 = (UINT32*)p; p += 0x20000;
            snaps[i].buffer = (UINT32*)p; p += 0x20000;
            snaps[i].mesh = m ? m + 1 + i : NULL;
        }
    }
    if (prot_0229) DrvProtRAM = (UINT8*)BurnMalloc(0x8000);
    if (prot_5881) {
        DrvProtRAM = (UINT8*)BurnMalloc(0x10000);
        sega_315_5881_init(prot_5881, prot_5881_source_read);
    }

    memset(DrvBackupRAM, 0xff, 0x4000);
    if (DrvLoadRoms()) return 1;

    if (powsled_main) {
        // the main unit isn't dumped: the relay program set to main mode, node 0x200
        DrvMainROM[0x1571c] = 0x01;
        DrvMainROM[0x1584c] = 0x89;
        DrvMainROM[0x1585d] = 0xfd;
    }

    i960Init();
    i960Open(0);
    i960MapMemory(DrvMainROM,       0x00000000, 0x001fffff, MAP_READ);
    if (board_2a) {
        i960MapMemory(DrvMainRAM2,  0x00200000, 0x0023ffff, MAP_READ | MAP_WRITE);
    } else {
        i960MapMemory(DrvMainRAM2,  0x00200000, 0x0021ffff, MAP_READ | MAP_WRITE);
        i960MapMemory(DrvMainROM + 0x20000, 0x00220000, 0x0023ffff, MAP_READ);
    }
    i960MapMemory(DrvWorkRAM,       0x00500000, 0x005fffff, MAP_READ | MAP_WRITE);
    for (INT32 m = 0; m < 4; m++)
        i960MapMemory((UINT8*)DrvBufferRAM, 0x00900000 + m * 0x20000, 0x0091ffff + m * 0x20000, MAP_READ | MAP_WRITE);
    i960MapMemory(DrvCtrlRAM,       0x00e00000, 0x00e00fff, MAP_READ | MAP_WRITE);
    for (INT32 m = 0; m < 4; m++) {
        UINT32 base = ((m & 1) ? 0x00100000 : 0) + ((m & 2) ? 0x00010000 : 0);
        i960MapMemory(DrvTileRAM,   0x01000000 + base, 0x0100ffff + base, MAP_READ);    // writes are drawn up to the beam first
    }
    i960MapMemory(DrvCharRAM,       0x01080000, 0x010fffff, MAP_READ);  // writes expand the chars
    i960MapMemory(DrvCharRAM,       0x01180000, 0x011fffff, MAP_READ);
    i960MapMemory(DrvCommRAM,       0x01a00000, 0x01a03fff, MAP_READ | MAP_WRITE);
    i960MapMemory(DrvCommRAM,       0x01a10000, 0x01a13fff, MAP_READ | MAP_WRITE);
    i960MapMemory(DrvBackupRAM,     0x01d00000, 0x01d03fff, MAP_READ | MAP_WRITE);
    if (gtx_prot) { // the banked rom is over 0x02c00000-0x02cfffff
        i960MapMemory(DrvDataROM,       0x02000000, 0x02bfffff, MAP_READ);
        i960MapMemory(DrvDataROM + 0xd00000, 0x02d00000, 0x03ffffff, MAP_READ);
    } else {
        i960MapMemory(DrvDataROM,       0x02000000, 0x03ffffff, MAP_READ);
    }
    i960MapMemory(DrvDataROM + 0x1000000, 0x06000000, 0x06ffffff, MAP_READ);
    if (BOARD_2BC) {
        // texture ram, 1MB each
        for (INT32 m = 0; m < 2; m++) {
            i960MapMemory((UINT8*)DrvTexRAM[0], 0x11000000 + m * 0x100000, 0x110fffff + m * 0x100000, MAP_READ);    // writes change the 3d drawing
            i960MapMemory((UINT8*)DrvTexRAM[1], 0x11200000 + m * 0x100000, 0x112fffff + m * 0x100000, MAP_READ);
        }
        i960SetBurst(0x11400000, 0x1140ffff, 1);
    } else {
        for (INT32 m = 0; m < 2; m++) {
            i960MapMemory((UINT8*)DrvTexRAM[0], 0x12000000 + m * 0x200000, 0x121fffff + m * 0x200000, MAP_READ);
            i960MapMemory((UINT8*)DrvTexRAM[1], 0x12400000 + m * 0x200000, 0x125fffff + m * 0x200000, MAP_READ);
        }
        i960SetBurst(0x12800000, 0x1281ffff, 1);
    }
    if (has_fb) i960MapMemory((UINT8*)DrvFbRAM, 0x11600000, 0x116fffff, MAP_READ | MAP_WRITE);
    i960SetBurst(0x01800000, 0x0181bfff, 1);
    if (!BOARD_2BC) {
        i960SetBurst(0x00804000, 0x00807fff, 1);    // the tgp's program and function ports, as MAME
        i960SetBurst(0x00880000, 0x00883fff, 1);
    }
    if (prot_5881) i960SetBurst(0x01d80000, 0x01d8ffff, 1);
    i960SetReadByteHandler(main_read_byte);
    i960SetReadWordHandler(main_read_word);
    i960SetReadDwordHandler(main_read_dword);
    i960SetWriteByteHandler(main_write_byte);
    i960SetWriteWordHandler(main_write_word);
    i960SetWriteDwordHandler(main_write_dword);
    i960Close();

    if (!BOARD_2BC) {
        mb86233Init();
        mb86233Open(0);
        mb86233SetProgram(DrvTgpProgram, 0xfff);
        mb86233SetDataHandlers(tgp_data_read, tgp_data_write);
        mb86233SetIOHandlers(tgp_io_read, tgp_io_write);
        mb86233SetRFHandlers(tgp_rf_read, tgp_rf_write);
        mb86233Close();
    }

    if (board_2b) {
        sharcInit(SHARC_BOOT_HOST);
        sharcSetReadHandler(sharc_data_read);
        sharcSetWriteHandler(sharc_data_write);
    }

    if (board_2c) {
        mb86235Init();
        mb86235SetProgram(DrvTgpx4Program);
        mb86235SetExternalHandlers(tgpx4_data_read, tgpx4_data_write);
        mb86235SetFifoHandlers(tgp_fifo_in_read, tgp_fifo_out_write, tgpx4_fifo_status, tgpx4_fifo_clear);
    }

    if (board_2a) {
        scsp_board_init();
        if (m1snd_2a) {
            M1AudioInit(1, DrvSndROM, DrvSndRAM, DrvPCMROM[0], DrvPCMROM[1], 0);
            m1snd_buffer = (INT16*)BurnMalloc(0x2000 * 2 * sizeof(INT16));
        }
    } else {
        M1AudioInit(0, DrvSndROM, DrvSndRAM, DrvPCMROM[0], DrvPCMROM[1], 0);

        M1IOInit(io_board2, DrvIOROM, DrvIORAM, DrvDPRAM, DrvInputs, DrvDips, analog_values);
        M1IOSetFpgaRead(gun_read);
    }

    set_sound_volumes();

    EEPROMInit(&eeprom_interface_93C46);
    if (has_eeprom_default && !EEPROMAvailable()) {
        UINT8 tmp[0x80];
        for (INT32 i = 0; i < 0x80; i += 2) { tmp[i] = eeprom_default[i + 1]; tmp[i + 1] = eeprom_default[i]; } // little endian words
        EEPROMFill(tmp, 0, 0x80);
    }
    if (eeprom_settings && !EEPROMAvailable()) EEPROMFill(eeprom_settings, 0, 0x80);

    if (nHiresMode) {
        static const INT32 hires_heights[5] = { SCREEN_H, 720, 1080, 1440, 2160 };
        INT32 hires_h = hires_heights[nHiresMode];
        INT32 hires_w = hires_h * 4 / 3;
        BurnDrvSetVisibleSize(hires_w, hires_h);    // restored by BurnDrvExit()
        fHiresScaleX = (float)hires_w / SCREEN_W;
        fHiresScaleY = (float)hires_h / SCREEN_H;
        nHiresLodBias = (INT32)(log(sqrt((double)fHiresScaleX * fHiresScaleY)) / log(2.0) * 256.0 + 0.5);
    }

    if (gun_game) BurnGunInit(2, !GUN_ANALOG);  // over the screen as shown; the mounted guns have their own sights
    if (analog_layout == AN_DESERT) {
        BurnTrackballInit(1, 0x200);        // the turret (0x00-0xff << 2: finer steps), level at reset
        BurnTrackballConfigStartStopPoints(0, 0x000, 0x3ff, -1, -1);
    }

    GenericTilesInit();
    sega_315_5292_init(DrvTileRAM, DrvCharRAM, 0x80000, 0x3fff, SCREEN_W, SCREEN_H);

    Frame3D = (UINT32*)BurnMalloc(nScreenWidth * nScreenHeight * sizeof(UINT32));
    Fill3D = (UINT8*)BurnMalloc(nScreenWidth * nScreenHeight);
    HiresMapX = (INT32*)BurnMalloc(nScreenWidth * sizeof(INT32));
    HiresMapY = (INT32*)BurnMalloc(nScreenHeight * sizeof(INT32));
    HiresWX = (UINT16*)BurnMalloc(nScreenWidth * sizeof(UINT16));
    HiresWY = (UINT16*)BurnMalloc(nScreenHeight * sizeof(UINT16));
    HiresRows = (hires_rows*)BurnMalloc(M2_MAX_PARTS * sizeof(hires_rows));

    if (bHiresSharp) {
        hires_filter_map(HiresMapX, HiresWX, nScreenWidth, SCREEN_W);
        hires_filter_map(HiresMapY, HiresWY, nScreenHeight, SCREEN_H);
    } else {
        for (INT32 x = 0; x < nScreenWidth; x++) {
            INT32 sx = (INT32)((x + 0.5) * SCREEN_W / nScreenWidth);
            HiresMapX[x] = (sx < SCREEN_W) ? sx : (SCREEN_W - 1);
        }
        for (INT32 y = 0; y < nScreenHeight; y++) {
            INT32 sy = (INT32)((y + 0.5) * SCREEN_H / nScreenHeight);
            HiresMapY[y] = (sy < SCREEN_H) ? sy : (SCREEN_H - 1);
        }
    }
    render_threads_init();
    gamma_init();

    DrvDoReset(1);

    return 0;
}

static INT32 DrvExit()
{
    render_threads_exit();
    sega_315_5292_exit();
    GenericTilesExit();

    BurnFree(Frame3D);
    BurnFree(Fill3D);
    BurnFree(HiresMapX);
    BurnFree(HiresMapY);
    BurnFree(HiresWX);
    BurnFree(HiresWY);
    BurnFree(HiresRows);
    nHiresMode = 0;
    bHiresSharp = 0;
    nHiresLodBias = 0;

    i960Exit();
    if (!BOARD_2BC) mb86233Exit();
    if (board_2b) sharcExit();
    if (board_2c) mb86235Exit();
    if (board_2a) {
        SCSPExit();
        M1UsartSetMainTxHook(NULL);
        if (has_dsb) {
            DsbExit();
            if (has_dsb == 1) ZetExit();
        }
        if (m1snd_2a) {
            M1AudioExit();
            BurnFree(m1snd_buffer);
        }
    } else {
        M1AudioExit();
        ZetExit();
    }
    SekExit();
    EEPROMExit();

    if (gun_game || analog_layout == AN_DESERT) BurnGunExit();

    board_2a = 0;
    board_2b = 0;
    board_2c = 0;
    has_dsb = 0;
    analog_game = 0;
    io_board2 = 0;
    gun_game = 0;
    gun_pots_full = 0;
    gun_bel = 0;
    rchase2_seat = 0;
    ski_board = 0;
    airwlkrs_game = 0;
    samples_mirror = 0;
    poly_fill = 0;
    data_mirror = 0;
    tex_size = 0x1000000;
    tex_fill = 0;
    tex_size_hi = 0;
    poly_mirror = 0;
    m1snd_2a = 0;
    motion_board = 0;
    analog_layout = 0;
    has_eeprom_default = 0;
    eeprom_settings = NULL;
    BurnFree(DrvGtxROM);
    maxx_prot = 0;
    gtx_prot = 0;
    powsled_main = 0;

    BurnFreeMemIndex();

    for (INT32 i = 0; i < 3; i++) {
        BurnFree(poly_lists[i].polys);
        BurnFree(poly_lists[i].sorted);
        BurnFree(poly_lists[i].order);
    }
    poly_list = NULL;
    poly_sorted_list = NULL;
    BurnFree(GeoPool);
    BurnFree(MeshPool);
    mesh = NULL;
    geo_mesh = 0;
    has_fb = 0;
    geo_compact = 0;
    BurnFree(DrvProtRAM);
    prot_0229 = 0;
    if (prot_5881) sega_315_5881_exit();
    prot_5881 = 0;

    return 0;
}

static inline UINT32 rgb_scale(UINT32 a, UINT32 w)
{
    return ((((a & 0xff00ff) * w) >> 8) & 0xff00ff) | ((((a & 0x00ff00) * w) >> 8) & 0x00ff00);
}

static void hires_rows_reset(hires_rows *r)
{
    r->back_tag[0] = r->back_tag[1] = -1;
    r->front_tag[0] = r->front_tag[1] = -1;
}

// The 2d layers are area filtered: an output pixel straddles at most two native pixels per axis.
// Both passes are separable, the horizontally filtered native rows are cached (sy & 1 slot).
static UINT32 *back_row(hires_rows *r, INT32 sy)
{
    INT32 slot = sy & 1;
    UINT32 *out = r->back[slot];
    if (r->back_tag[slot] == sy) return out;
    r->back_tag[slot] = sy;

    UINT16 *src = BackDraw + sy * SCREEN_W;
    for (INT32 x = 0; x < nScreenWidth; x++) {
        UINT16 *t = src + HiresMapX[x];
        UINT32 wx = HiresWX[x];
        out[x] = (wx == 256) ? PalRGB[t[0]] : rgb_lerp(PalRGB[t[0]], PalRGB[t[1]], wx);
    }
    return out;
}

// premultiplied colour and coverage (0-256) of a front row, NULL if it's empty
static UINT32 *front_row(hires_rows *r, INT32 sy, UINT16 **alpha)
{
    INT32 slot = sy & 1;
    UINT32 *out = r->front[slot];
    *alpha = r->alpha[slot];
    if (r->front_tag[slot] != sy) {
        r->front_tag[slot] = sy;

        UINT16 *src = FrontDraw + sy * SCREEN_W;
        UINT16 any = 0;
        for (INT32 x = 0; x < SCREEN_W; x++) any |= src[x];
        r->front_used[slot] = (any != 0);

        if (any) {
            UINT16 *a = *alpha;
            for (INT32 x = 0; x < nScreenWidth; x++) {
                UINT16 *t = src + HiresMapX[x];
                UINT32 wx = HiresWX[x];
                UINT32 a0 = t[0] ? wx : 0;
                UINT32 a1 = (wx != 256 && t[1]) ? (256 - wx) : 0;
                UINT32 c0 = a0 ? PalRGB[t[0]] : 0;
                UINT32 c1 = a1 ? PalRGB[t[1]] : 0;
                a[x] = a0 + a1;
                out[x] = ((((c0 & 0xff00ff) * a0 + (c1 & 0xff00ff) * a1) >> 8) & 0xff00ff) |
                         ((((c0 & 0x00ff00) * a0 + (c1 & 0x00ff00) * a1) >> 8) & 0x00ff00);
            }
        }
    }
    return r->front_used[slot] ? out : NULL;
}

static inline void put_row(UINT32 *line, INT32 y)
{
    if (bOutRGB888) return;

    UINT8 *dst = pBurnDraw + y * nBurnPitch;

    if (nBurnBpp == 4) {
        for (INT32 x = 0; x < nScreenWidth; x++) {
            UINT32 rgb = line[x];
            ((UINT32*)dst)[x] = OutLut[0][rgb >> 16] | OutLut[1][(rgb >> 8) & 0xff] | OutLut[2][rgb & 0xff];
        }
    } else if (nBurnBpp == 3) {
        for (INT32 x = 0; x < nScreenWidth; x++) {
            UINT32 rgb = line[x];
            UINT32 c = OutLut[0][rgb >> 16] | OutLut[1][(rgb >> 8) & 0xff] | OutLut[2][rgb & 0xff];
            dst[x * 3 + 0] = c; dst[x * 3 + 1] = c >> 8; dst[x * 3 + 2] = c >> 16;
        }
    } else {
        for (INT32 x = 0; x < nScreenWidth; x++) {
            UINT32 rgb = line[x];
            ((UINT16*)dst)[x] = OutLut[0][rgb >> 16] | OutLut[1][(rgb >> 8) & 0xff] | OutLut[2][rgb & 0xff];
        }
    }
}

// tilemap B, then the 3d, then tilemap A (the second category) over it
static void compose_job(INT32 part)
{
    hires_rows *r = HiresRows + part;
    hires_rows_reset(r);

    INT32 ys, ye;
    render_band(part, &ys, &ye);

    for (INT32 y = ys; y < ye; y++) {
        UINT32 *poly = Frame3D + y * nScreenWidth;
        UINT8 *fill = Fill3D + y * nScreenWidth;
        UINT32 *line = bOutRGB888 ? (UINT32*)(pBurnDraw + y * nBurnPitch) : r->out;

        if (!bHiresSharp) {
            UINT16 *back = BackDraw + HiresMapY[y] * SCREEN_W;
            UINT16 *front = FrontDraw + HiresMapY[y] * SCREEN_W;

            for (INT32 x = 0; x < nScreenWidth; x++) {
                INT32 sx = HiresMapX[x];
                if (front[sx]) line[x] = PalRGB[front[sx]];
                else if (fill[x]) line[x] = poly[x];
                else line[x] = PalRGB[back[sx]];
            }

            put_row(line, y);
            continue;
        }

        INT32 sy = HiresMapY[y];
        UINT32 wy = HiresWY[y];
        UINT32 *bt = NULL, *bb = NULL;

        for (INT32 x = 0; x < nScreenWidth; x++) {
            if (fill[x]) {
                line[x] = poly[x];
                continue;
            }
            if (bt == NULL) {
                bt = back_row(r, sy);
                if (wy != 256) bb = back_row(r, sy + 1);
            }
            line[x] = bb ? rgb_lerp(bt[x], bb[x], wy) : bt[x];
        }

        UINT16 *at, *ab = NULL;
        UINT32 *pt = front_row(r, sy, &at);
        UINT32 *pb = (wy != 256) ? front_row(r, sy + 1, &ab) : NULL;

        if (pt || pb) {
            for (INT32 x = 0; x < nScreenWidth; x++) {
                UINT32 a, p;
                if (pb == NULL) {
                    if (wy == 256) {
                        a = at[x]; p = pt[x];
                    } else {
                        a = (at[x] * wy) >> 8; p = rgb_scale(pt[x], wy);
                    }
                } else if (pt == NULL) {
                    a = (ab[x] * (256 - wy)) >> 8; p = rgb_scale(pb[x], 256 - wy);
                } else {
                    a = (at[x] * wy + ab[x] * (256 - wy)) >> 8; p = rgb_lerp(pt[x], pb[x], wy);
                }
                if (a == 0) continue;

                line[x] = (a == 256) ? p : (p + rgb_scale(line[x], 256 - a));
            }
        }

        put_row(line, y);
    }
}

// render test mode: the i960 draws in the frame buffers, shown instead of the 3d (last bronx's
// title screen). its 15-bit colours go through the tilemaps' colour table
static void draw_framebuffer()
{
    UINT16 *fb = DrvFbRAM + (frame_number & 1) * 0x40000;
    UINT32 lut[3][32];

    for (INT32 i = 0; i < 32; i++) {
        lut[0][i] = gamma_table[DrvColorXlat[(0x0080 >> 1) + (i << 8)] & 0xff] << 16;
        lut[1][i] = gamma_table[DrvColorXlat[(0x4080 >> 1) + (i << 8)] & 0xff] << 8;
        lut[2][i] = gamma_table[DrvColorXlat[(0x8080 >> 1) + (i << 8)] & 0xff];
    }

    for (INT32 y = 0; y < nScreenHeight; y++) {
        INT32 fy = HiresMapY[y] + (512 - 384) - crtc_yoffset;
        UINT32 *dst = Frame3D + y * nScreenWidth;
        memset(Fill3D + y * nScreenWidth, 1, nScreenWidth);

        for (INT32 x = 0; x < nScreenWidth; x++) {
            INT32 fx = HiresMapX[x] - crtc_xoffset;
            if ((fx | fy) & ~0x1ff) { dst[x] = 0; continue; }
            UINT16 c = BURN_ENDIAN_SWAP_INT16(fb[fy * 512 + fx]);
            dst[x] = lut[0][(c >> 5) & 0x1f] | lut[1][(c >> 10) & 0x1f] | lut[2][c & 0x1f];
        }
    }
}

static INT32 DrvDraw()
{
    // the color tables can change any entry
    for (INT32 i = 0; i < 0x2000; i++) {
        UINT16 c = DrvPalRAM[i];
        UINT8 r = gamma_table[DrvColorXlat[(0x0080 >> 1) + (((c >>  0) & 0x1f) << 8)] & 0xff];
        UINT8 g = gamma_table[DrvColorXlat[(0x4080 >> 1) + (((c >>  5) & 0x1f) << 8)] & 0xff];
        UINT8 b = gamma_table[DrvColorXlat[(0x8080 >> 1) + (((c >> 10) & 0x1f) << 8)] & 0xff];
        PalRGB[i] = rgb_out(r, g, b);
    }

    if (DrvRecalc) {
        for (INT32 i = 0; i < 256; i++) {
            OutLut[0][i] = BurnHighCol(i, 0, 0, 0);
            OutLut[1][i] = BurnHighCol(0, i, 0, 0);
            OutLut[2][i] = BurnHighCol(0, 0, i, 0);
        }
        bOutRGB888 = (nBurnBpp == 4) && (BurnHighCol(0x12, 0x34, 0x56, 0) == 0x123456);
        DrvRecalc = 0;
    }

    // not drawn by the last frame (state load, frame not shown): from the current tile ram
    if (tile_lines_done < SCREEN_H) {
        tile_lines_done = 0;
        tile_skip = 0;
        tile_draw_lines(SCREEN_H);
    }

    if (render_busy) {
        render_finish();
        frame3d_serial = async_serial;
        frame3d_gen = async_gen;
    }

    if (render_test_mode || !(nBurnLayer & 2)) {
        if (render_test_mode && has_fb && (nBurnLayer & 2)) draw_framebuffer();
        else memset(Fill3D, 0, nScreenWidth * nScreenHeight);
        frame3d_serial = 0;
    } else {
        INT32 n = draw_list_pick();
        if (frame3d_serial != poly_lists[n].serial || frame3d_gen != render_gen) {
            draw_list = &poly_lists[n];
            render_run(render_polygons_job, render_polygons_parts());
            frame3d_serial = poly_lists[n].serial;
            frame3d_gen = render_gen;
        }
    }

    render_run(compose_job, nM2Workers + 1);

    if (gun_game) BurnGunDrawTargets();

    return 0;
}

// a stick or mouse move covers as much of the screen at a higher resolution
static INT16 gun_move(INT16 v, INT32 len, INT32 native)
{
    if (len <= native || bBurnGunPositionalMode) return v;

    INT32 m = v * len / native;
    return (m > 0x7fff) ? 0x7fff : (m < -0x8000) ? -0x8000 : m;
}

static void gun_make_inputs(INT32 p)
{
    BurnGunMakeInputs(p, gun_move(DrvGun[p * 2 + 0], nScreenWidth, SCREEN_W), gun_move(DrvGun[p * 2 + 1], nScreenHeight, SCREEN_H));
}

static void DrvMakeInputs()
{
    memset(DrvInputs, 0xff, sizeof(DrvInputs));

    for (INT32 i = 0; i < 8; i++) {
        DrvInputs[0] ^= (DrvJoy1[i] & 1) << i;
        DrvInputs[1] ^= (DrvJoy2[i] & 1) << i;
        DrvInputs[2] ^= (DrvJoy3[i] & 1) << i;
        DrvInputs[3] ^= (DrvJoy5[i] & 1) << i;
        DrvInputs[4] ^= (DrvJoy6[i] & 1) << i;
    }

    if (analog_layout == AN_WAVERUNR) DrvInputs[2] &= ~0x08;    // the safety sensor is active high

    if (analog_layout == AN_TOPSKATR) {
        // the foot sensors are on while a foot stands on the board, the buttons lift it
        DrvInputs[0] ^= 0x20;
        DrvInputs[1] ^= 0x01;
    }

    memset(analog_values, 0xff, sizeof(analog_values));

    if (GUN_ANALOG) {
        // the mounted guns' potentiometers: for x then y, the values putting the game's sight on the
        // screen's first pixel, on a middle point (pot, screen position), on the last pixel. The rail
        // chase 2 games aim each gun from its own side of the cabinet, the middle point being its rest
        static const INT32 range[4][2][2][4] = {
            { { { 0x70, 0xb1, 247, 0xf2 }, { 0x1e, 0x61, 191, 0xa4 } },     // gunblade, from its sights
              { { 0x0f, 0x4f, 247, 0x90 }, { 0x1e, 0x61, 191, 0xa4 } } },
            { { { 0xbf, 0x82, 180, 0x3f }, { 0xc0, 0x73, 218, 0x2a } },     // rail chase 2, from its sights
              { { 0xc0, 0x7d, 315, 0x40 }, { 0xc0, 0x73, 218, 0x2a } } },
            { { { 0x40, 0x80, 183, 0xc0 }, { 0x40, 0x80, 188, 0xd4 } },     // rail chase 2 (older), from its sights
              { { 0x40, 0x80, 305, 0xc0 }, { 0x40, 0x80, 188, 0xd4 } } },
            { { {   94, 180, 247, 266 }, { 184, 96, 191, 7 } },     // behind enemy lines, from its crosshair with the
              { {  -11,  75, 247, 161 }, { 184, 96, 191, 7 } } },       // default eeprom's calibration (y: high at the top)
        };
        static const INT32 channel[2][2][2] = { { { 0, 2 }, { 1, 3 } }, { { 1, 3 }, { 0, 2 } } };   // x, y of each player
        const INT32 game = gun_bel ? 3 : (gun_game == 3) ? 0 : gun_pots_full ? 2 : 1;

        for (INT32 p = 0; p < 2; p++) {
            gun_make_inputs(p);

            INT32 pos[2] = { ((BurnGunX[p] >> 8) + 8) * SCREEN_W / nScreenWidth, ((BurnGunY[p] >> 8) + 8) * SCREEN_H / nScreenHeight };
            const INT32 last[2] = { SCREEN_W - 1, SCREEN_H - 1 };

            for (INT32 a = 0; a < 2; a++) {
                const INT32 *rg = range[game][p][a];
                INT32 s = pos[a];
                if (s < 0) s = 0; else if (s > last[a]) s = last[a];

                INT32 v = (s <= rg[2]) ? (rg[0] + ((rg[1] - rg[0]) * s) / rg[2]) : (rg[1] + ((rg[3] - rg[1]) * (s - rg[2])) / (last[a] - rg[2]));
                analog_values[channel[gun_game - 3][p][a]] = (v < 0) ? 0 : (v > 0xff) ? 0xff : v;
            }
        }
    } else if (gun_game) {
        // port ranges of the guns over the screen: x min, x max, y min, y max
        static const INT32 range[3][2][4] = {
            { { 0x083, 0x276, 0x024, 0x1a9 }, { 0x080, 0x273, 0x027, 0x1a9 } },
            { { 137, 630, 36, 425 }, { 134, 627, 36, 425 } },
            { { 173, 596, 87, 380 }, { 163, 596, 87, 380 } }
        };

        gun_offscreen = 0;
        for (INT32 p = 0; p < 2; p++) {
            const INT32 *rg = range[(gun_game == 5) ? 2 : (gun_game - 1)][p];
            gun_make_inputs(p);

            INT32 x = ((BurnGunX[p] >> 8) + 8) * SCREEN_W / nScreenWidth;
            INT32 y = ((BurnGunY[p] >> 8) + 8) * SCREEN_H / nScreenHeight;
            if (x < 0) x = 0; else if (x > SCREEN_W - 1) x = SCREEN_W - 1;
            if (y < 0) y = 0; else if (y > SCREEN_H - 1) y = SCREEN_H - 1;

            INT32 gx = rg[0] + (x * (rg[1] - rg[0])) / (SCREEN_W - 1);
            INT32 gy = rg[2] + (y * (rg[3] - rg[2])) / (SCREEN_H - 1);

            // the reload button shoots off the screen
            INT32 off = 0;
            if (DrvJoy4[4 + p] & 1) {
                gx = rg[0];
                DrvInputs[1] &= ~(1 << p);
                off = 1;
            }

            // only the outermost pixels count as off the screen (where pointing off it ends up),
            // not a 5% border that turns shots near the edges into reloads
            if (x < GUN_EDGE || x >= SCREEN_W - GUN_EDGE || y < GUN_EDGE || y >= SCREEN_H - GUN_EDGE) off = 1;
            if (off) gun_offscreen |= 1 << p;

            gun_values[p * 2 + 0] = gy;
            gun_values[p * 2 + 1] = gx;
        }

        if (!board_2a && (DrvDips[3] & 0x40)) DrvInputs[2] &= ~0x02;    // virtua cop: no enemies
    }

    if (analog_layout == AN_DAYTONA || analog_layout == AN_SRALLY) {
        // sequential shifting on the h-pattern gearbox: n, 1, 2, 3, 4
        static const UINT8 gear_value[5] = { 0, 2, 1, 6, 5 };
        UINT8 shift = (DrvJoy4[0] & 1) | ((DrvJoy4[1] & 1) << 1);
        if ((shift & 1) && !(gear_prev & 1) && gear_sel < 4) gear_sel++;
        if ((shift & 2) && !(gear_prev & 2) && gear_sel > 0) gear_sel--;
        gear_prev = shift;
        DrvInputs[1] = (DrvInputs[1] & ~0x70) | (gear_value[gear_sel] << 4);
    }

    switch (analog_layout) {
        case AN_DAYTONA:
            analog_values[0] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x20, 0xe0);
            analog_values[1] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x20, 0xe0);
            analog_values[2] = ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x20, 0xe0);
            break;

        case AN_SRALLY:
        case AN_DESERT:
            analog_values[0] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
            analog_values[1] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            if (analog_layout == AN_SRALLY) {
                analog_values[2] = ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
                DrvInputs[2] = (DrvJoy4[2] & 1) ? 0xff : 0x00;  // hand brake, a lever on in2
            } else {
                // desert tank: the stick moves the turret, which stays where it's left
                BurnTrackballConfig(0, AXIS_NORMAL, AXIS_NORMAL);
                BurnTrackballFrame(0, DrvAnalogPort2, 0, 0, 8);
                BurnTrackballUpdate(0);
                analog_values[2] = BurnTrackballReadWord(0, 0) >> 2;
                // the shift lever is a toggle on in1 bit 0
                if ((DrvJoy4[0] & 1) && !(gear_prev & 1)) gear_sel ^= 1;
                gear_prev = DrvJoy4[0] & 1;
                if (gear_sel & 1) DrvInputs[1] &= ~0x01;
            }
            break;

        case AN_BIKE:
            // throttle, brake, bank (leaning right lowers it)
            analog_values[0] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[1] = ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[2] = 0xff - ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
            break;

        case AN_DYNABB:     // the bats
            analog_values[0] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[1] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            break;

        case AN_INDY500:
        case AN_SGT24H:     // super gt's pedals read 0xff at rest
            analog_values[0] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
            analog_values[1] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[2] = ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            if (analog_layout == AN_SGT24H) {
                analog_values[1] = 0xff - analog_values[1];
                analog_values[2] = 0xff - analog_values[2];
            }
            break;

        case AN_WAVERUNR:   // handle bar, roll, throttle lever (released at 0xff: a trigger), pitch
            analog_values[0] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
            analog_values[1] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE, 0x00, 0xff);
            analog_values[2] = 0xff - ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[3] = 0xff - ProcessAnalog(DrvAnalogPort3, 0, INPUT_DEADZONE, 0x00, 0xff);
            break;

        case AN_POWSLED:    // the pedals of each sled, right then left, on the odd channels
            analog_values[1] = ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[3] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[5] = ProcessAnalog(DrvAnalogPort2, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            analog_values[7] = ProcessAnalog(DrvAnalogPort3, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
            break;

        case AN_SKISUPRG:   // swing, inclining
        case AN_SEGAWSKI:   // slide
        case AN_TOPSKATR:   // the board: curving, slide (leaning right lowers the first)
            analog_values[0] = 0xff - ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
            if (analog_layout == AN_TOPSKATR) {
                // the slide from two inputs (triggers), a low value going left
                INT32 l = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
                INT32 r = ProcessAnalog(DrvAnalogPort3, 0, INPUT_DEADZONE | INPUT_LINEAR | INPUT_MIGHTBEDIGITAL, 0x00, 0xff);
                INT32 v = 0x80 + (r - l) / 2;
                analog_values[1] = (v < 0) ? 0 : (v > 0xff) ? 0xff : v;
            } else {
                analog_values[1] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE, 0x00, 0xff);
            }
            break;

        case AN_SKYTARGET:
            // the stick: y on channel 0, x (right lowers it) on channel 2
            analog_values[0] = ProcessAnalog(DrvAnalogPort1, 0, INPUT_DEADZONE, 0x00, 0xff);
            analog_values[2] = 0xff - ProcessAnalog(DrvAnalogPort0, 0, INPUT_DEADZONE, 0x00, 0xff);
            break;
    }
}

static void run_i960_until(INT32 target)
{
    while (i960TotalCycles() < target) {
        INT32 todo = target - i960TotalCycles();
        INT32 next = timers_next_event();
        if (next < todo) todo = next;
        if (todo < 1) todo = 1;
        i960Run(todo);
        timers_check();
    }
}

// model 2a: the scsp board, no i/o cpu
// manx tt dx: the model 1 sound board's 68000 (cpu 1) and its timers
static void m1snd_2a_run(INT32 target)
{
    SekClose();
    SekOpen(1);
    BurnTimerUpdate(target);
    M1AudioIRQUpdate();
    SekClose();
    SekOpen(0);
}

static INT32 srally_box_find(INT32 w)
{
    static const UINT32 sig[13] = { 0x90a03000, 0, 0x92f03000, 0, 0x3d052018, 0x8ca83000, 0, 0x92a83000, 0, 0x84041000, 0x8ca83000, 0, 0x92a83000 };
    UINT32 *ram = (UINT32*)DrvWorkRAM;

    for (INT32 i = 0; i < 13; i++) {
        if (sig[i] && BURN_ENDIAN_SWAP_INT32(ram[w - 4 + i]) != sig[i]) return 0;
    }

    UINT32 radius = BURN_ENDIAN_SWAP_INT32(ram[w + 2]);
    UINT32 box = BURN_ENDIAN_SWAP_INT32(ram[w + 7]);
    if ((radius & 0xfff00003) != 0x00500000 || (box & 0xfff00003) != 0x00500000) return 0;

    INT32 e = (radius & 0xfffff) / 4;
    UINT32 op = BURN_ENDIAN_SWAP_INT32(ram[e]);
    srally_box_jump = 0x08000000 | ((box - radius) & 0x00fffffc);   // b box
    if (op != SRALLY_BOX_ENTRY_OP && op != srally_box_jump) return 0;

    srally_box_entry = e;
    return 1;
}

static void srally_box_patch()
{
    UINT32 *ram = (UINT32*)DrvWorkRAM;
    INT32 enable = DrvDips[3] & 0x40;

    if (srally_box_entry >= 0) {
        UINT32 op = BURN_ENDIAN_SWAP_INT32(ram[srally_box_entry]);
        if (op != SRALLY_BOX_ENTRY_OP && op != srally_box_jump) srally_box_entry = -1;  // code reloaded
    }

    if (srally_box_entry < 0) {
        // the scan is only worth it with the patch enabled (at most every 64 frames) or after a load
        if (!srally_box_search && (!enable || (vblank_count & 63))) return;
        srally_box_search = 0;

        for (INT32 w = 4; w < 0x100000 / 4 - 9 && srally_box_entry < 0; w++) {
            if (BURN_ENDIAN_SWAP_INT32(ram[w]) == 0x3d052018) srally_box_find(w);
        }
        if (srally_box_entry < 0) return;   // the code isn't copied to ram yet
    }

    ram[srally_box_entry] = BURN_ENDIAN_SWAP_INT32(enable ? srally_box_jump : SRALLY_BOX_ENTRY_OP);
}

// the 68000 stops at each scsp timer interrupt, which it then takes on time
static void scsp_run(INT32 target)
{
    while (SekTotalCycles() < target) {
        INT32 next = SCSPNextEvent();
        if (next > target || next <= SekTotalCycles()) next = target;
        SekRun(next - SekTotalCycles());
        SCSPSync();
    }
}

static INT32 DrvFrame2A()
{
    const INT32 nCyclesSnd = (INT32)(((INT64)SCSP_CPU_CLOCK * I960_CYCLES_FRAME) / I960_CLOCK);
    const INT32 nCyclesM1 = (INT32)(((INT64)M1AUDIO_CLOCK * I960_CYCLES_FRAME) / I960_CLOCK);
    const INT32 nCyclesDsb = (INT32)(((INT64)DSB_CLOCK * I960_CYCLES_FRAME) / I960_CLOCK);
    const INT32 nCyclesDsb2 = (INT32)(((INT64)DSB2_CLOCK * I960_CYCLES_FRAME) / I960_CLOCK);

    i960Open(0);
    if (!BOARD_2BC) mb86233Open(0);
    SekOpen(0);

    for (INT32 i = 0; i < VTOTAL; i++)
    {
        if (i == VBLANK_LINE) {
            tile_draw_lines(SCREEN_H);
            frame_number = vblank_count++;  // the frame count latched at vblank, before this frame is counted

            if ((videocontrol & 1) == 0 || (frame_number & 1) == 0) geo_parse();

            irq_raise(0);
            comm_tick();
        }

        run_i960_until((INT32)(((INT64)I960_CYCLES_FRAME * (i + 1)) / VTOTAL));
        tgp_sync();

        INT32 ticks = (i960TotalCycles() / USART_DIV) - usart_ticks_done;
        usart_ticks_done += ticks;
        M1UsartAdvance(0, ticks);
        if (m1snd_2a) M1UsartAdvance(1, ticks);
        sound_ready_check();

        scsp_run((INT32)(((INT64)nCyclesSnd * (i + 1)) / VTOTAL));

        if (m1snd_2a) m1snd_2a_run((INT32)(((INT64)nCyclesM1 * (i + 1)) / VTOTAL));

        if (has_dsb == 1) {
            M1UsartAdvance(M1_USART_DSB, ticks);
            ZetOpen(0);
            DsbIRQUpdate();
            ZetRun((INT32)(((INT64)nCyclesDsb * (i + 1)) / VTOTAL) - ZetTotalCycles());
            ZetClose();
        }

        if (has_dsb == 2) {
            M1UsartAdvance(M1_USART_DSB, ticks);
            SekClose();
            SekOpen(1);
            Dsb2Run((INT32)(((INT64)nCyclesDsb2 * (i + 1)) / VTOTAL) - SekTotalCycles());
            SekClose();
            SekOpen(0);
        }
    }

    if (m1snd_2a) {
        SekClose();
        SekOpen(1);
        BurnTimerEndFrame(nCyclesM1);
        SekClose();
        SekOpen(0);
    }

    tgp_sync();
    tgp_lead = copro_total_cycles() - tgp_target();
    if (tgp_lead < 0) tgp_lead = 0;

    {
        INT32 done = i960TotalCycles();
        for (INT32 t = 0; t < 4; t++) timer_start[t] -= done;
        usart_ticks_done -= done / USART_DIV;
    }

    SCSPUpdate(pBurnSoundOut, nBurnSoundLen);

    if (m1snd_2a && pBurnSoundOut) {
        SekClose();
        SekOpen(1);
        M1AudioUpdate(m1snd_buffer, nBurnSoundLen);
        SekClose();
        SekOpen(0);
        for (INT32 n = 0; n < nBurnSoundLen * 2; n++) pBurnSoundOut[n] = BURN_SND_CLIP(pBurnSoundOut[n] + m1snd_buffer[n]);
    }

    if (has_dsb) DsbRender(pBurnSoundOut, nBurnSoundLen);

    SekClose();
    if (!BOARD_2BC) mb86233Close();
    i960Close();

    if (pBurnDraw) {
        BurnDrvRedraw();
    }

    return 0;
}

static INT32 DrvFrame()
{
    if (DrvReset) {
        DrvDoReset(1);
    }

    DrvMakeInputs();

    i960NewFrame();
    if (!BOARD_2BC) mb86233NewFrame();
    if (board_2b) sharcNewFrame();
    if (board_2c) mb86235NewFrame();
    copro_idle(tgp_lead);
    SekNewFrame();
    if (has_dsb == 1 || board_2a == false) ZetNewFrame();

    tile_lines_done = 0;
    tile_skip = (pBurnDraw == NULL);

    list_hist[2] = list_hist[1];
    list_hist[1] = list_hist[0];

    render_latch();
    if (pBurnDraw) render_kick();

    const INT32 nCyclesIO = (INT32)(((INT64)(io_board2 ? M1IO2_CLOCK : M1IO_CLOCK) * I960_CYCLES_FRAME) / I960_CLOCK);
    const INT32 nCyclesSnd = (INT32)(((INT64)M1AUDIO_CLOCK * I960_CYCLES_FRAME) / I960_CLOCK);

    if (analog_layout == AN_SRALLY) srally_box_patch();
    if (board_2a) return DrvFrame2A();

    i960Open(0);
    mb86233Open(0);
    SekOpen(0);
    ZetOpen(0);

    for (INT32 i = 0; i < VTOTAL; i++)
    {
        if (i == VBLANK_LINE) {
            tile_draw_lines(SCREEN_H);
            frame_number = vblank_count++;  // the frame count latched at vblank, before this frame is counted

            // at 30Hz the geometrizer starts a frame every other vblank
            if ((videocontrol & 1) == 0 || (frame_number & 1) == 0) geo_parse();

            irq_raise(0);
            comm_tick();
        }

        run_i960_until((INT32)(((INT64)I960_CYCLES_FRAME * (i + 1)) / VTOTAL));
        tgp_sync();

        ZetRun((INT32)(((INT64)nCyclesIO * (i + 1)) / VTOTAL) - ZetTotalCycles());

        INT32 ticks = (i960TotalCycles() / USART_DIV) - usart_ticks_done;
        usart_ticks_done += ticks;
        M1UsartAdvance(0, ticks);
        M1UsartAdvance(1, ticks);
        sound_ready_check();
        M1AudioIRQUpdate();

        BurnTimerUpdate((INT32)(((INT64)nCyclesSnd * (i + 1)) / VTOTAL));
    }

    BurnTimerEndFrame(nCyclesSnd);

    tgp_sync();
    tgp_lead = copro_total_cycles() - tgp_target();
    if (tgp_lead < 0) tgp_lead = 0;

    // timers and the usart clock run across frames: rebase them on the new frame's cycle count
    {
        INT32 done = i960TotalCycles();
        for (INT32 t = 0; t < 4; t++) timer_start[t] -= done;
        usart_ticks_done -= done / USART_DIV;
    }

    if (pBurnSoundOut) {
        M1AudioUpdate(pBurnSoundOut, nBurnSoundLen);
    }

    ZetClose();
    SekClose();
    mb86233Close();
    i960Close();

    if (pBurnDraw) {
        BurnDrvRedraw();
    }

    return 0;
}

static INT32 DrvScan(INT32 nAction, INT32 *pnMin)
{
    struct BurnArea ba;

    if (pnMin) {
        *pnMin = 0x029702;
    }

    if (nAction & ACB_MEMORY_RAM) {
        memset(&ba, 0, sizeof(ba));
        ba.Data   = AllRam;
        ba.nLen   = RamEnd - AllRam;
        ba.szName = "All Ram";
        BurnAcb(&ba);

        if (has_fb) {
            ba.Data   = DrvFbRAM;
            ba.nLen   = 0x100000;
            ba.szName = "Frame buffers";
            BurnAcb(&ba);
        }
    }

    if (nAction & ACB_DRIVER_DATA) {
        i960Scan(nAction);
        if (!BOARD_2BC) mb86233Scan(nAction);
        if (board_2b) sharcScan(nAction);
        if (board_2c) mb86235Scan(nAction);
        SekScan(nAction);

        if (board_2a) {
            SCSPScan(nAction, pnMin);
            if (m1snd_2a) M1AudioScan(nAction, pnMin);
            SCAN_VAR(io_port);
            SCAN_VAR(io_config);
            SCAN_VAR(io_mode);
            SCAN_VAR(io_analog);
            SCAN_VAR(scsp_bank);
            SCAN_VAR(gun_mux);
            SCAN_VAR(rchase2_cmd);
            SCAN_VAR(key_matrix);
            SCAN_VAR(motion_cmds);
            if (has_dsb) {
                if (has_dsb == 1) ZetScan(nAction);
                DsbScan(nAction);
            }
        } else {
            ZetScan(nAction);
            M1AudioScan(nAction, pnMin);
            M1IOScan(nAction);
        }
        EEPROMScan(nAction, pnMin);
        M1UsartScan(nAction);
        if (gun_game || analog_layout == AN_DESERT) BurnGunScan();

        SCAN_VAR(intreq);
        SCAN_VAR(intena);
        SCAN_VAR(timer_val);
        SCAN_VAR(timer_orig);
        SCAN_VAR(timer_start);
        SCAN_VAR(timer_run);
        SCAN_VAR(coproctl);
        SCAN_VAR(coprocnt);
        SCAN_VAR(geoctl);
        SCAN_VAR(geocnt);
        SCAN_VAR(geo_write_start);
        SCAN_VAR(geo_read_start);
        SCAN_VAR(videocontrol);
        SCAN_VAR(render_mode);
        SCAN_VAR(render_test_mode);
        SCAN_VAR(render_unk);
        SCAN_VAR(frame_number);
        SCAN_VAR(ctrlmode);
        SCAN_VAR(usart_ticks_done);
        SCAN_VAR(comm_cn);
        SCAN_VAR(comm_fg);
        SCAN_VAR(comm_zfg);
        SCAN_VAR(comm_enable);
        SCAN_VAR(comm_alive);
        SCAN_VAR(comm_timer);
        SCAN_VAR(comm_id);
        SCAN_VAR(comm_count);
        SCAN_VAR(comm_zfg_delay);
        SCAN_VAR(comm_q_rd);
        SCAN_VAR(comm_q_count);
        SCAN_VAR(comm_queue);

        // the older lists are only for a redraw or the frame right after a load
        const INT32 old_lists = !(nAction & (ACB_RUNAHEAD | ACB_NET_OPT));

        SCAN_VAR(master_z_clip);
        SCAN_VAR(snap_cur);
        SCAN_VAR(snap_count);
        SCAN_VAR(list_hist);
        if (nAction & ACB_READ) {
            geo_snap *o = &snaps[(snap_cur + 1) % 3];
            geo_snap *m = &snaps[(snap_cur + 2) % 3];
            snap_saved = 0;
            if (old_lists && o->ok && o->buf_ok) snap_saved |= 1;
            if ((snap_saved & 1) && m->buf_ok) snap_saved |= 2;
        }
        SCAN_VAR(snap_saved);
        for (INT32 a = 0; a < 3; a++) {
            geo_snap *d = &snaps[(snap_cur + 3 - a) % 3];
            if (a && !old_lists) continue;
            if (a != 1) {   // the middle one is rebuilt from the oldest
                ScanVar(d->tex, 0x20000, (char*)"geo texture ram");
                ScanVar(d->log, 0x8000, (char*)"geo log ram");
                ScanVar(d->poly0, 0x20000, (char*)"geo polygon ram 0");
                ScanVar(d->poly1, 0x20000, (char*)"geo polygon ram 1");
                ScanVar(&d->raster, sizeof(m2_raster), (char*)"geo raster");
                ScanVar(&d->geo, sizeof(m2_geo), (char*)"geo");
                if (geo_mesh) ScanVar(d->mesh, sizeof(m2_geo_mesh), (char*)"geo mesh");
            }
            ScanVar(d->buffer, 0x20000, (char*)"geo display list");
            SCAN_VAR(d->read_start);
            SCAN_VAR(d->z_clip);
        }

        // the tilemaps drawn as the beam went and the 3d's latched tables, only for a redraw right
        // after a load
        if (!(nAction & (ACB_RUNAHEAD | ACB_2RUNAHEAD | ACB_NET_OPT))) {
            ScanVar(BackDraw, SCREEN_W * SCREEN_H * sizeof(UINT16), (char*)"tilemaps back");
            ScanVar(FrontDraw, SCREEN_W * SCREEN_H * sizeof(UINT16), (char*)"tilemaps front");
            SCAN_VAR(tile_lines_done);
            SCAN_VAR(r3d);
            ScanVar(R3DPal, 0x2000, (char*)"3d palette");
            ScanVar(R3DXlat, 0xc000, (char*)"3d color tables");
            ScanVar(R3DLuma, 0x8000, (char*)"3d luma");
        }

        if (prot_0229) {
            ScanVar(DrvProtRAM, 0x8000, (char*)"prot ram");
            SCAN_VAR(p229);
        }
        if (prot_5881) {
            ScanVar(DrvProtRAM, 0x10000, (char*)"prot ram");
            sega_315_5881_scan(nAction);
        }
        SCAN_VAR(crtc_xoffset);
        SCAN_VAR(crtc_yoffset);
        SCAN_VAR(render_xoffs);
        SCAN_VAR(render_yoffs);
        SCAN_VAR(gear_sel);
        SCAN_VAR(gear_prev);
        SCAN_VAR(vblank_count);
        SCAN_VAR(poly_count_reg);
        SCAN_VAR(maxx_state);
        SCAN_VAR(gtx_state);
        SCAN_VAR(fifo_in);
        SCAN_VAR(fifo_out);
        SCAN_VAR(tgp_wait_in);
        SCAN_VAR(tgp_wait_out);
        SCAN_VAR(tgp_halted);
        SCAN_VAR(tgp_lead);
        SCAN_VAR(tgp_bank);
        SCAN_VAR(tgp_sincos_base);
        SCAN_VAR(tgp_inv_base);
        SCAN_VAR(tgp_isqrt_base);
        SCAN_VAR(tgp_atan_base);
    }

    if (nAction & ACB_NVRAM) {
        memset(&ba, 0, sizeof(ba));
        ba.Data   = DrvBackupRAM;
        ba.nLen   = 0x4000;
        ba.szName = "Backup RAM";
        BurnAcb(&ba);
    }

    if ((nAction & ACB_WRITE) && (nAction & ACB_DRIVER_DATA)) {
        live_lost = 1;
        for (INT32 a = 0; a < 3; a++) {
            INT32 n = (snap_cur + 3 - a) % 3;
            if (a == 0) snaps[n].ok = snaps[n].buf_ok = 1;
            if (a == 1) { snaps[n].ok = 0; snaps[n].buf_ok = (snap_saved >> 1) & 1; }
            if (a == 2) snaps[n].ok = snaps[n].buf_ok = snap_saved & 1;
            list_ok[n] = (a >= snap_count);
            if (list_ok[n]) list_clear(n);
        }

        if (nAction & (ACB_RUNAHEAD | ACB_2RUNAHEAD | ACB_NET_OPT)) {
            tile_lines_done = 0;
            render_latch();
        }
    }

    if (nAction & ACB_WRITE) {
        sega_315_5292_recalc();
        DrvRecalc = 1;
        render_gen++;
        if (!(nAction & (ACB_RUNAHEAD | ACB_2RUNAHEAD | ACB_NET_OPT))) srally_box_search = 1;
    }

    return 0;
}

// -----------------------------------------------------------------------------
// Games

// model1io / model1io2 bios, the drivers are in d_model1.cpp

static struct BurnRomInfo emptyRomDesc[] = {
    { "", 0, 0, 0 },
};

static struct BurnRomInfo model1ioRomDesc[] = {
    { "epr-14869.25",  0x10000, 0x6187cd7a, BRF_BIOS | BRF_ESS }, //  0 Virtua Racing
    { "epr-14869b.25", 0x10000, 0x2d093304, BRF_BIOS | BRF_OPT }, //  1 Virtua Fighter, Star Wars Arcade
    { "epr-14869c.25", 0x10000, 0x24b68e64, BRF_BIOS | BRF_OPT }, //  2 Daytona USA
};

static struct BurnRomInfo model1io2RomDesc[] = {
    { "epr-16891.6", 0x10000, 0xa33f84d1, BRF_BIOS | BRF_ESS }, //  0 Wing War
    { "epr-18021.6", 0x10000, 0x5551837e, BRF_BIOS | BRF_OPT }, //  1 NetMerc
    { "epr-17181.6", 0x10000, 0x1add2b82, BRF_BIOS | BRF_OPT }, //  2 Virtua Cop
};

// Daytona USA (Revision A)

static struct BurnRomInfo daytonaRomDesc[] = {
    { "epr-16722a.12",   0x020000, 0x48b94318, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-16723a.13",   0x020000, 0x8af8b32d, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-16528.10",    0x200000, 0x9ce591f6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-16529.11",    0x200000, 0xf7095eaf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-16808.8",     0x200000, 0x44f1f5a0, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-16809.9",     0x200000, 0x37a2dd12, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-16724a.6",    0x080000, 0x469f10fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-16725a.7",    0x080000, 0xba0df8db, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-16537.ic28",  0x200000, 0x36b7c35a, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-16536.ic29",  0x200000, 0x6d6afed9, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "mpr-16523.ic16",  0x200000, 0x2f484d42, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-16518.ic20",  0x200000, 0xdf683bf7, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-16524.ic17",  0x200000, 0x34658bd7, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-16519.ic21",  0x200000, 0xfacd1c81, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-16525.ic18",  0x200000, 0xfb517521, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-16520.ic22",  0x200000, 0xd66bd9bd, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-16772.ic19",  0x200000, 0x770ed912, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-16771.ic23",  0x200000, 0xa2205124, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-16522.25",    0x200000, 0x55d39a57, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-16521.24",    0x200000, 0xaf1934fb, ROM_TEX | BRF_GRA             }, // 19
    { "mpr-16770.27",    0x200000, 0xf9fa7bfb, ROM_TEX | BRF_GRA             }, // 20
    { "mpr-16769.26",    0x200000, 0xe57429e9, ROM_TEX | BRF_GRA             }, // 21

    { "epr-16726.bin",   0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 22 Communication Board

    { "epr-16720.7",     0x020000, 0x8e73cffd, ROM_M1SND | BRF_PRG | BRF_ESS }, // 23 68K Code
    { "epr-16721.8",     0x020000, 0x1bb3b7b7, ROM_M1SND | BRF_PRG | BRF_ESS }, // 24

    { "mpr-16491.32",    0x200000, 0x89920903, ROM_MPCM0 | BRF_SND           }, // 25 MultiPCM #1 Samples
    { "mpr-16492.33",    0x200000, 0x459e701b, ROM_MPCM0 | BRF_SND           }, // 26
    { "mpr-16493.4",     0x200000, 0x9990db15, ROM_MPCM1 | BRF_SND           }, // 27 MultiPCM #2 Samples
    { "mpr-16494.5",     0x200000, 0x600e1d6c, ROM_MPCM1 | BRF_SND           }, // 28

    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 29 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 30
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                       }, // 31 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                       }, // 32
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                       }, // 33 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                       }, // 34

    { "epr-16488a.ic12", 0x010000, 0x546c5d1a, ROM_DRIVE | BRF_PRG           }, // 35 Drive Board
};

STDROMPICKEXT(daytona, daytona, model1io)
STD_ROM_FN(daytona)

static INT32 DaytonaInit()
{
    analog_game = 1;
    analog_layout = AN_DAYTONA;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvDaytona = {
    "daytona", NULL, "model1io", NULL, "1994",
    "Daytona USA (Revision A)\0", NULL, "Sega", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, daytonaRomInfo, daytonaRomName, NULL, NULL, NULL, NULL, DaytonaInputInfo, DaytonaDIPInfo,
    DaytonaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Daytona USA Special Edition (Revision A)

static struct BurnRomInfo daytonaseRomDesc[] = {
    { "epr-17369a.12",   0x020000, 0x3bc6ca62, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17370a.13",   0x020000, 0x5d1c74e4, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-16528.10",    0x200000, 0x9ce591f6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-16529.11",    0x200000, 0xf7095eaf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-16808.8",     0x200000, 0x44f1f5a0, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-16809.9",     0x200000, 0x37a2dd12, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-17371.6",     0x080000, 0x7478f0d2, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-17372.7",     0x080000, 0x308a06a9, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-16537.ic28",  0x200000, 0x36b7c35a, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-16536.ic29",  0x200000, 0x6d6afed9, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "mpr-16523.ic16",  0x200000, 0x2f484d42, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-16518.ic20",  0x200000, 0xdf683bf7, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-16524.ic17",  0x200000, 0x34658bd7, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-16519.ic21",  0x200000, 0xfacd1c81, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-16525.ic18",  0x200000, 0xfb517521, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-16520.ic22",  0x200000, 0xd66bd9bd, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-16772.ic19",  0x200000, 0x770ed912, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-16771.ic23",  0x200000, 0xa2205124, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-16522.25",    0x200000, 0x55d39a57, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-16521.24",    0x200000, 0xaf1934fb, ROM_TEX | BRF_GRA             }, // 19
    { "mpr-16770.27",    0x200000, 0xf9fa7bfb, ROM_TEX | BRF_GRA             }, // 20
    { "mpr-16769.26",    0x200000, 0xe57429e9, ROM_TEX | BRF_GRA             }, // 21

    { "epr-16726.bin",   0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 22 Communication Board

    { "epr-16720.7",     0x020000, 0x8e73cffd, ROM_M1SND | BRF_PRG | BRF_ESS }, // 23 68K Code
    { "epr-16721.8",     0x020000, 0x1bb3b7b7, ROM_M1SND | BRF_PRG | BRF_ESS }, // 24

    { "mpr-16491.32",    0x200000, 0x89920903, ROM_MPCM0 | BRF_SND           }, // 25 MultiPCM #1 Samples
    { "mpr-16492.33",    0x200000, 0x459e701b, ROM_MPCM0 | BRF_SND           }, // 26
    { "mpr-16493.4",     0x200000, 0x9990db15, ROM_MPCM1 | BRF_SND           }, // 27 MultiPCM #2 Samples
    { "mpr-16494.5",     0x200000, 0x600e1d6c, ROM_MPCM1 | BRF_SND           }, // 28

    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 29 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 30
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                       }, // 31 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                       }, // 32
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                       }, // 33 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                       }, // 34

    { "epr-16488a.ic12", 0x010000, 0x546c5d1a, ROM_DRIVE | BRF_PRG           }, // 35 Drive Board
};

STDROMPICKEXT(daytonase, daytonase, model1io)
STD_ROM_FN(daytonase)

struct BurnDriver BurnDrvDaytonase = {
    "daytonase", "daytona", "model1io", NULL, "1994",
    "Daytona USA Special Edition (Revision A)\0", NULL, "Sega", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, daytonaseRomInfo, daytonaseRomName, NULL, NULL, NULL, NULL, DaytonaInputInfo, DaytonaDIPInfo,
    DaytonaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Daytona USA

static struct BurnRomInfo daytona93RomDesc[] = {
    { "epr-16530a.12",   0x020000, 0x39e962b5, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-16531a.13",   0x020000, 0x693126eb, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-16528.10",    0x200000, 0x9ce591f6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-16529.11",    0x200000, 0xf7095eaf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-16526.8",     0x200000, 0x5273b8b5, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-16527.9",     0x200000, 0xfc4cb0ef, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-16534a.6",    0x100000, 0x1bb0d72d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-16535a.7",    0x100000, 0x459a8bfb, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-16537.ic28",  0x200000, 0x36b7c35a, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-16536.ic29",  0x200000, 0x6d6afed9, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "mpr-16523.ic16",  0x200000, 0x2f484d42, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-16518.ic20",  0x200000, 0xdf683bf7, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-16524.ic17",  0x200000, 0x34658bd7, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-16519.ic21",  0x200000, 0xfacd1c81, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-16525.ic18",  0x200000, 0xfb517521, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-16520.ic22",  0x200000, 0xd66bd9bd, ROM_POLY | BRF_GRA            }, // 15
    { "epr-16646.ic19",  0x080000, 0x7ba9fd6b, ROM_POLY | BRF_GRA            }, // 16
    { "epr-16645.ic23",  0x080000, 0x78fe0b8a, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-16522.25",    0x200000, 0x55d39a57, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-16521.24",    0x200000, 0xaf1934fb, ROM_TEX | BRF_GRA             }, // 19
    { "mpr-16517.27",    0x200000, 0x4705d3dd, ROM_TEX | BRF_GRA             }, // 20
    { "mpr-16516.26",    0x200000, 0xa260d45d, ROM_TEX | BRF_GRA             }, // 21

    { "epr-16726.bin",   0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 22 Communication Board

    { "epr-16489.7",     0x020000, 0xc20e543e, ROM_M1SND | BRF_PRG | BRF_ESS }, // 23 68K Code
    { "epr-16490.8",     0x020000, 0xc24edaab, ROM_M1SND | BRF_PRG | BRF_ESS }, // 24

    { "mpr-16491.32",    0x200000, 0x89920903, ROM_MPCM0 | BRF_SND           }, // 25 MultiPCM #1 Samples
    { "mpr-16492.33",    0x200000, 0x459e701b, ROM_MPCM0 | BRF_SND           }, // 26
    { "mpr-16493.4",     0x200000, 0x9990db15, ROM_MPCM1 | BRF_SND           }, // 27 MultiPCM #2 Samples
    { "mpr-16494.5",     0x200000, 0x600e1d6c, ROM_MPCM1 | BRF_SND           }, // 28

    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 29 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 30
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                       }, // 31 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                       }, // 32
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                       }, // 33 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                       }, // 34

    { "epr-16488a.ic12", 0x010000, 0x546c5d1a, ROM_DRIVE | BRF_PRG           }, // 35 Drive Board
};

STDROMPICKEXT(daytona93, daytona93, model1io)
STD_ROM_FN(daytona93)

struct BurnDriver BurnDrvDaytona93 = {
    "daytona93", "daytona", "model1io", NULL, "1993",
    "Daytona USA\0", NULL, "Sega", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, daytona93RomInfo, daytona93RomName, NULL, NULL, NULL, NULL, DaytonaInputInfo, DaytonaDIPInfo,
    DaytonaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Daytona USA (with Saturn advertisements)

static struct BurnRomInfo daytonasRomDesc[] = {
    { "epr-17965.ic12",  0x020000, 0xf022b3da, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17966.ic13",  0x020000, 0xf9e4ece5, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-16528.10",    0x200000, 0x9ce591f6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-16529.11",    0x200000, 0xf7095eaf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-16808.8",     0x200000, 0x44f1f5a0, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-16809.9",     0x200000, 0x37a2dd12, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-17967.ic6",   0x080000, 0xa94d8690, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-17968.ic7",   0x080000, 0x9d5a92c6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-16537.ic28",  0x200000, 0x36b7c35a, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-16536.ic29",  0x200000, 0x6d6afed9, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "mpr-16523.ic16",  0x200000, 0x2f484d42, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-16518.ic20",  0x200000, 0xdf683bf7, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-16524.ic17",  0x200000, 0x34658bd7, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-16519.ic21",  0x200000, 0xfacd1c81, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-16525.ic18",  0x200000, 0xfb517521, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-16520.ic22",  0x200000, 0xd66bd9bd, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-16772.ic19",  0x200000, 0x770ed912, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-16771.ic23",  0x200000, 0xa2205124, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-16522.25",    0x200000, 0x55d39a57, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-16521.24",    0x200000, 0xaf1934fb, ROM_TEX | BRF_GRA             }, // 19
    { "mpr-16770.27",    0x200000, 0xf9fa7bfb, ROM_TEX | BRF_GRA             }, // 20
    { "mpr-16769.26",    0x200000, 0xe57429e9, ROM_TEX | BRF_GRA             }, // 21

    { "epr-16726.bin",   0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 22 Communication Board

    { "epr-16720.7",     0x020000, 0x8e73cffd, ROM_M1SND | BRF_PRG | BRF_ESS }, // 23 68K Code
    { "epr-16721.8",     0x020000, 0x1bb3b7b7, ROM_M1SND | BRF_PRG | BRF_ESS }, // 24

    { "mpr-16491.32",    0x200000, 0x89920903, ROM_MPCM0 | BRF_SND           }, // 25 MultiPCM #1 Samples
    { "mpr-16492.33",    0x200000, 0x459e701b, ROM_MPCM0 | BRF_SND           }, // 26
    { "mpr-16493.4",     0x200000, 0x9990db15, ROM_MPCM1 | BRF_SND           }, // 27 MultiPCM #2 Samples
    { "mpr-16494.5",     0x200000, 0x600e1d6c, ROM_MPCM1 | BRF_SND           }, // 28

    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 29 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 30
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                       }, // 31 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                       }, // 32
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                       }, // 33 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                       }, // 34

    { "epr-16488a.ic12", 0x010000, 0x546c5d1a, ROM_DRIVE | BRF_PRG           }, // 35 Drive Board
};

STDROMPICKEXT(daytonas, daytonas, model1io)
STD_ROM_FN(daytonas)

struct BurnDriver BurnDrvDaytonas = {
    "daytonas", "daytona", "model1io", NULL, "1994",
    "Daytona USA (with Saturn advertisements)\0", NULL, "Sega", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, daytonasRomInfo, daytonasRomName, NULL, NULL, NULL, NULL, DaytonaInputInfo, DaytonaDIPInfo,
    DaytonaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Daytona USA (To The MAXX)

static struct BurnRomInfo daytonamRomDesc[] = {
    { "maxx.12",         0x020000, 0x604ef2d9, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "maxx.13",         0x020000, 0x7d319970, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-16528.10",    0x200000, 0x9ce591f6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-16529.11",    0x200000, 0xf7095eaf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-16808.8",     0x200000, 0x44f1f5a0, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-16809.9",     0x200000, 0x37a2dd12, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-16724a.6",    0x080000, 0x469f10fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-16725a.7",    0x080000, 0xba0df8db, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-16537.ic28",  0x200000, 0x36b7c35a, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-16536.ic29",  0x200000, 0x6d6afed9, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "mpr-16523.ic16",  0x200000, 0x2f484d42, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-16518.ic20",  0x200000, 0xdf683bf7, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-16524.ic17",  0x200000, 0x34658bd7, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-16519.ic21",  0x200000, 0xfacd1c81, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-16525.ic18",  0x200000, 0xfb517521, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-16520.ic22",  0x200000, 0xd66bd9bd, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-16772.ic19",  0x200000, 0x770ed912, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-16771.ic23",  0x200000, 0xa2205124, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-16522.25",    0x200000, 0x55d39a57, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-16521.24",    0x200000, 0xaf1934fb, ROM_TEX | BRF_GRA             }, // 19
    { "mpr-16770.27",    0x200000, 0xf9fa7bfb, ROM_TEX | BRF_GRA             }, // 20
    { "mpr-16769.26",    0x200000, 0xe57429e9, ROM_TEX | BRF_GRA             }, // 21

    { "epr-16726.bin",   0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 22 Communication Board

    { "epr-16720.7",     0x020000, 0x8e73cffd, ROM_M1SND | BRF_PRG | BRF_ESS }, // 23 68K Code
    { "epr-16721.8",     0x020000, 0x1bb3b7b7, ROM_M1SND | BRF_PRG | BRF_ESS }, // 24

    { "mpr-16491.32",    0x200000, 0x89920903, ROM_MPCM0 | BRF_SND           }, // 25 MultiPCM #1 Samples
    { "mpr-16492.33",    0x200000, 0x459e701b, ROM_MPCM0 | BRF_SND           }, // 26
    { "mpr-16493.4",     0x200000, 0x9990db15, ROM_MPCM1 | BRF_SND           }, // 27 MultiPCM #2 Samples
    { "mpr-16494.5",     0x200000, 0x600e1d6c, ROM_MPCM1 | BRF_SND           }, // 28

    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 29 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 30
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                       }, // 31 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                       }, // 32
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                       }, // 33 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                       }, // 34

    { "epr-16488a.ic12", 0x010000, 0x546c5d1a, ROM_DRIVE | BRF_PRG           }, // 35 Drive Board
    { "maxx.14",         0x020000, 0x2debfce0, ROM_I960 | BRF_PRG | BRF_ESS  }, // 36 i960 Code (third)
    { "pic.bin",         0x004280, 0x00000000, BRF_OPT | BRF_NODUMP          }, // 37 PIC (not dumped)
};

STDROMPICKEXT(daytonam, daytonam, model1io)
STD_ROM_FN(daytonam)

static INT32 DaytonamInit()
{
    maxx_prot = 1;
    analog_game = 1;
    analog_layout = AN_DAYTONA;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvDaytonam = {
    "daytonam", "daytona", "model1io", NULL, "2001",
    "Daytona USA (To The MAXX)\0", NULL, "hack (Kyle Hodgetts)", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE | BDF_HACK, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, daytonamRomInfo, daytonamRomName, NULL, NULL, NULL, NULL, DaytonaInputInfo, DaytonaDIPInfo,
    DaytonamInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Daytona USA (GTX 2004 Edition)

static struct BurnRomInfo daytonagtxRomDesc[] = {
    { "gtx.12",          0x020000, 0x08283a6f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "gtx.13",          0x020000, 0xf9b356ae, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-16528.10",    0x200000, 0x9ce591f6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-16529.11",    0x200000, 0xf7095eaf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-16808.8",     0x200000, 0x44f1f5a0, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-16809.9",     0x200000, 0x37a2dd12, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-16724a.6",    0x080000, 0x469f10fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-16725a.7",    0x080000, 0xba0df8db, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-16537.ic28",  0x200000, 0x36b7c35a, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-16536.ic29",  0x200000, 0x6d6afed9, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "mpr-16523.ic16",  0x200000, 0x2f484d42, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-16518.ic20",  0x200000, 0xdf683bf7, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-16524.ic17",  0x200000, 0x34658bd7, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-16519.ic21",  0x200000, 0xfacd1c81, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-16525.ic18",  0x200000, 0xfb517521, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-16520.ic22",  0x200000, 0xd66bd9bd, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-16772.ic19",  0x200000, 0x770ed912, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-16771.ic23",  0x200000, 0xa2205124, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-16522.25",    0x200000, 0x55d39a57, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-16521.24",    0x200000, 0xaf1934fb, ROM_TEX | BRF_GRA             }, // 19
    { "mpr-16770.27",    0x200000, 0xf9fa7bfb, ROM_TEX | BRF_GRA             }, // 20
    { "mpr-16769.26",    0x200000, 0xe57429e9, ROM_TEX | BRF_GRA             }, // 21

    { "epr-16726.bin",   0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 22 Communication Board

    { "epr-16720.7",     0x020000, 0x8e73cffd, ROM_M1SND | BRF_PRG | BRF_ESS }, // 23 68K Code
    { "epr-16721.8",     0x020000, 0x1bb3b7b7, ROM_M1SND | BRF_PRG | BRF_ESS }, // 24

    { "mpr-16491.32",    0x200000, 0x89920903, ROM_MPCM0 | BRF_SND           }, // 25 MultiPCM #1 Samples
    { "mpr-16492.33",    0x200000, 0x459e701b, ROM_MPCM0 | BRF_SND           }, // 26
    { "mpr-16493.4",     0x200000, 0x9990db15, ROM_MPCM1 | BRF_SND           }, // 27 MultiPCM #2 Samples
    { "mpr-16494.5",     0x200000, 0x600e1d6c, ROM_MPCM1 | BRF_SND           }, // 28

    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 29 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 30
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                       }, // 31 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                       }, // 32
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                       }, // 33 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                       }, // 34

    { "epr-16488a.ic12", 0x010000, 0x546c5d1a, ROM_DRIVE | BRF_PRG           }, // 35 Drive Board
    { "bank0.bin",       0x080000, 0x21b603b4, ROM_GTX | BRF_PRG | BRF_ESS   }, // 36 Banked data
    { "bank1.bin",       0x080000, 0xc1971f23, ROM_GTX | BRF_PRG | BRF_ESS   }, // 37
};

STDROMPICKEXT(daytonagtx, daytonagtx, model1io)
STD_ROM_FN(daytonagtx)

static INT32 DaytonagtxInit()
{
    gtx_prot = 1;
    analog_game = 1;
    analog_layout = AN_DAYTONA;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvDaytonagtx = {
    "daytonagtx", "daytona", "model1io", NULL, "2003",
    "Daytona USA (GTX 2004 Edition)\0", NULL, "hack (Kyle Hodgetts)", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE | BDF_HACK, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, daytonagtxRomInfo, daytonagtxRomName, NULL, NULL, NULL, NULL, DaytonaInputInfo, DaytonaDIPInfo,
    DaytonagtxInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Cop (Revision B)

static struct BurnRomInfo vcopRomDesc[] = {
    { "epr-17166b.12", 0x020000, 0xa5647c59, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17167b.13", 0x020000, 0xf5dde26a, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-17160a.14", 0x020000, 0x267f3242, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-17161a.15", 0x020000, 0xf7126876, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3

    { "mpr-17164.10",  0x200000, 0xac5fc501, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-17165.11",  0x200000, 0x82296d00, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-17162.8",   0x200000, 0x60ddd41e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-17163.9",   0x200000, 0x8c1f9dc8, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-17168a.6",  0x080000, 0x59091a37, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "epr-17169a.7",  0x080000, 0x0495808d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9

    { "mpr-17159.16",  0x200000, 0xe218727d, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-17156.20",  0x200000, 0xc4f4aabf, ROM_POLY | BRF_GRA            }, // 11

    { "mpr-17158.25",  0x200000, 0x1108d1ec, ROM_TEX | BRF_GRA             }, // 12 Textures
    { "mpr-17157.24",  0x200000, 0xcf31e33d, ROM_TEX | BRF_GRA             }, // 13

    { "epr-17170.7",   0x020000, 0x06a38ae2, ROM_M1SND | BRF_PRG | BRF_ESS }, // 14 68K Code
    { "epr-17171.8",   0x020000, 0xb5e436f8, ROM_M1SND | BRF_PRG | BRF_ESS }, // 15

    { "mpr-17172.32",  0x100000, 0xab22cac3, ROM_MPCM0 | BRF_SND           }, // 16 MultiPCM #1 Samples
    { "mpr-17173.33",  0x100000, 0x3cb4005c, ROM_MPCM0 | BRF_SND           }, // 17
    { "mpr-17174.4",   0x200000, 0xa50369cc, ROM_MPCM1 | BRF_SND           }, // 18 MultiPCM #2 Samples
    { "mpr-17175.5",   0x200000, 0x9136d43c, ROM_MPCM1 | BRF_SND           }, // 19

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 20 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 21
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                       }, // 22 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                       }, // 23
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                       }, // 24 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                       }, // 25
};

STDROMPICKEXT(vcop, vcop, model1io2)
STD_ROM_FN(vcop)

static INT32 VcopInit()
{
    io_board2 = 1;
    gun_game = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvVcop = {
    "vcop", NULL, "model1io2", NULL, "1994",
    "Virtua Cop (Revision B)\0", NULL, "Sega", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, vcopRomInfo, vcopRomName, NULL, NULL, NULL, NULL, VcopInputInfo, VcopDIPInfo,
    VcopInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Cop (Revision A)

static struct BurnRomInfo vcopaRomDesc[] = {
    { "epr-17166a.12", 0x020000, 0x702566e6, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17167a.13", 0x020000, 0x9b8e05a8, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-17160a.14", 0x020000, 0x267f3242, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-17161a.15", 0x020000, 0xf7126876, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3

    { "mpr-17164.10",  0x200000, 0xac5fc501, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-17165.11",  0x200000, 0x82296d00, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-17162.8",   0x200000, 0x60ddd41e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-17163.9",   0x200000, 0x8c1f9dc8, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-17168a.6",  0x080000, 0x59091a37, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "epr-17169a.7",  0x080000, 0x0495808d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9

    { "mpr-17159.16",  0x200000, 0xe218727d, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-17156.20",  0x200000, 0xc4f4aabf, ROM_POLY | BRF_GRA            }, // 11

    { "mpr-17158.25",  0x200000, 0x1108d1ec, ROM_TEX | BRF_GRA             }, // 12 Textures
    { "mpr-17157.24",  0x200000, 0xcf31e33d, ROM_TEX | BRF_GRA             }, // 13

    { "epr-17170.7",   0x020000, 0x06a38ae2, ROM_M1SND | BRF_PRG | BRF_ESS }, // 14 68K Code
    { "epr-17171.8",   0x020000, 0xb5e436f8, ROM_M1SND | BRF_PRG | BRF_ESS }, // 15

    { "mpr-17172.32",  0x100000, 0xab22cac3, ROM_MPCM0 | BRF_SND           }, // 16 MultiPCM #1 Samples
    { "mpr-17173.33",  0x100000, 0x3cb4005c, ROM_MPCM0 | BRF_SND           }, // 17
    { "mpr-17174.4",   0x200000, 0xa50369cc, ROM_MPCM1 | BRF_SND           }, // 18 MultiPCM #2 Samples
    { "mpr-17175.5",   0x200000, 0x9136d43c, ROM_MPCM1 | BRF_SND           }, // 19

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 20 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 21
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                       }, // 22 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                       }, // 23
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                       }, // 24 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                       }, // 25
};

STDROMPICKEXT(vcopa, vcopa, model1io2)
STD_ROM_FN(vcopa)

struct BurnDriver BurnDrvVcopa = {
    "vcopa", "vcop", "model1io2", NULL, "1994",
    "Virtua Cop (Revision A)\0", NULL, "Sega", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, vcopaRomInfo, vcopaRomName, NULL, NULL, NULL, NULL, VcopInputInfo, VcopDIPInfo,
    VcopInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Fighter 2 (Version 2.1)

static struct BurnRomInfo vf2RomDesc[] = {
    { "epr-18385.12",  0x020000, 0x78ed2d41, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-18386.13",  0x020000, 0x3418f428, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-18387.14",  0x020000, 0x124a8453, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-18388.15",  0x020000, 0x8d347980, ROM_I960 | BRF_PRG | BRF_ESS }, //  3

    { "mpr-17560.10",  0x200000, 0xd1389864, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-17561.11",  0x200000, 0xb98d0101, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-17558.8",   0x200000, 0x4b15f5a6, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-17559.9",   0x200000, 0xd3264de6, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-17566.6",   0x200000, 0xfb41ef98, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-17567.7",   0x200000, 0xc3396922, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-17564.4",   0x200000, 0xd8062489, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-17565.5",   0x200000, 0x0517c6e9, ROM_DATA | BRF_PRG | BRF_ESS }, // 11

    { "mpr-17554.16",  0x200000, 0x27896d82, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-17548.20",  0x200000, 0xc95facc2, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-17555.17",  0x200000, 0x4df2810b, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-17549.21",  0x200000, 0xe0bce0e6, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-17556.18",  0x200000, 0x41a47616, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-17550.22",  0x200000, 0xc36ff3f5, ROM_POLY | BRF_GRA           }, // 17

    { "mpr-17553.25",  0x200000, 0x5da1c5d3, ROM_TEX | BRF_GRA            }, // 18 Textures
    { "mpr-17552.24",  0x200000, 0xe91e7427, ROM_TEX | BRF_GRA            }, // 19
    { "mpr-17547.27",  0x200000, 0xbe940431, ROM_TEX | BRF_GRA            }, // 20
    { "mpr-17546.26",  0x200000, 0x042a194b, ROM_TEX | BRF_GRA            }, // 21

    { "epr-17574.30",  0x080000, 0x4d4c3a55, ROM_SCSP | BRF_PRG | BRF_ESS }, // 22 68K Code

    { "mpr-17573.31",  0x200000, 0xe43557fe, ROM_SAMPLES | BRF_SND        }, // 23 Samples
    { "mpr-17572.32",  0x200000, 0x4febecc8, ROM_SAMPLES | BRF_SND        }, // 24
    { "mpr-17571.36",  0x200000, 0x51caa584, ROM_SAMPLES | BRF_SND        }, // 25
    { "mpr-17570.37",  0x200000, 0xbccd324b, ROM_SAMPLES | BRF_SND        }, // 26

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 27 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 28
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 29 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 30
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 31 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 32

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 33 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 34
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 35
};

STD_ROM_PICK(vf2)
STD_ROM_FN(vf2)

static INT32 Model2AInit()
{
    board_2a = 1;
    tex_fill = 0xff;
    return DrvInit();
}

struct BurnDriver BurnDrvVf2 = {
    "vf2", NULL, NULL, NULL, "1994",
    "Virtua Fighter 2 (Version 2.1)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, vf2RomInfo, vf2RomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    Model2AInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Fighter 2 (Revision B)

static struct BurnRomInfo vf2bRomDesc[] = {
    { "epr-17568b.12", 0x020000, 0x5d966bbf, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-17569b.13", 0x020000, 0x0b8c1ccc, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-17562b.14", 0x020000, 0xb778d4eb, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-17563b.15", 0x020000, 0xa05c15f6, ROM_I960 | BRF_PRG | BRF_ESS }, //  3

    { "mpr-17560.10",  0x200000, 0xd1389864, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-17561.11",  0x200000, 0xb98d0101, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-17558.8",   0x200000, 0x4b15f5a6, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-17559.9",   0x200000, 0xd3264de6, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-17566.6",   0x200000, 0xfb41ef98, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-17567.7",   0x200000, 0xc3396922, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-17564.4",   0x200000, 0xd8062489, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-17565.5",   0x200000, 0x0517c6e9, ROM_DATA | BRF_PRG | BRF_ESS }, // 11

    { "mpr-17554.16",  0x200000, 0x27896d82, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-17548.20",  0x200000, 0xc95facc2, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-17555.17",  0x200000, 0x4df2810b, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-17549.21",  0x200000, 0xe0bce0e6, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-17556.18",  0x200000, 0x41a47616, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-17550.22",  0x200000, 0xc36ff3f5, ROM_POLY | BRF_GRA           }, // 17

    { "mpr-17553.25",  0x200000, 0x5da1c5d3, ROM_TEX | BRF_GRA            }, // 18 Textures
    { "mpr-17552.24",  0x200000, 0xe91e7427, ROM_TEX | BRF_GRA            }, // 19
    { "mpr-17547.27",  0x200000, 0xbe940431, ROM_TEX | BRF_GRA            }, // 20
    { "mpr-17546.26",  0x200000, 0x042a194b, ROM_TEX | BRF_GRA            }, // 21

    { "epr-17574.30",  0x080000, 0x4d4c3a55, ROM_SCSP | BRF_PRG | BRF_ESS }, // 22 68K Code

    { "mpr-17573.31",  0x200000, 0xe43557fe, ROM_SAMPLES | BRF_SND        }, // 23 Samples
    { "mpr-17572.32",  0x200000, 0x4febecc8, ROM_SAMPLES | BRF_SND        }, // 24
    { "mpr-17571.36",  0x200000, 0x51caa584, ROM_SAMPLES | BRF_SND        }, // 25
    { "mpr-17570.37",  0x200000, 0xbccd324b, ROM_SAMPLES | BRF_SND        }, // 26

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 27 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 28
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 29 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 30
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 31 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 32

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 33 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 34
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 35
};

STD_ROM_PICK(vf2b)
STD_ROM_FN(vf2b)

struct BurnDriver BurnDrvVf2b = {
    "vf2b", "vf2", NULL, NULL, "1994",
    "Virtua Fighter 2 (Revision B)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, vf2bRomInfo, vf2bRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    Model2AInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Fighter 2 (Revision A)

static struct BurnRomInfo vf2aRomDesc[] = {
    { "epr-17568a.12", 0x020000, 0x5b10f232, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-17569a.13", 0x020000, 0x17c208e0, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-17562a.14", 0x020000, 0xdb68a01a, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-17563a.15", 0x020000, 0x4696439d, ROM_I960 | BRF_PRG | BRF_ESS }, //  3

    { "mpr-17560.10",  0x200000, 0xd1389864, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-17561.11",  0x200000, 0xb98d0101, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-17558.8",   0x200000, 0x4b15f5a6, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-17559.9",   0x200000, 0xd3264de6, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-17566.6",   0x200000, 0xfb41ef98, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-17567.7",   0x200000, 0xc3396922, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-17564.4",   0x200000, 0xd8062489, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-17565.5",   0x200000, 0x0517c6e9, ROM_DATA | BRF_PRG | BRF_ESS }, // 11

    { "mpr-17554.16",  0x200000, 0x27896d82, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-17548.20",  0x200000, 0xc95facc2, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-17555.17",  0x200000, 0x4df2810b, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-17549.21",  0x200000, 0xe0bce0e6, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-17556.18",  0x200000, 0x41a47616, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-17550.22",  0x200000, 0xc36ff3f5, ROM_POLY | BRF_GRA           }, // 17

    { "mpr-17553.25",  0x200000, 0x5da1c5d3, ROM_TEX | BRF_GRA            }, // 18 Textures
    { "mpr-17552.24",  0x200000, 0xe91e7427, ROM_TEX | BRF_GRA            }, // 19
    { "mpr-17547.27",  0x200000, 0xbe940431, ROM_TEX | BRF_GRA            }, // 20
    { "mpr-17546.26",  0x200000, 0x042a194b, ROM_TEX | BRF_GRA            }, // 21

    { "epr-17574.30",  0x080000, 0x4d4c3a55, ROM_SCSP | BRF_PRG | BRF_ESS }, // 22 68K Code

    { "mpr-17573.31",  0x200000, 0xe43557fe, ROM_SAMPLES | BRF_SND        }, // 23 Samples
    { "mpr-17572.32",  0x200000, 0x4febecc8, ROM_SAMPLES | BRF_SND        }, // 24
    { "mpr-17571.36",  0x200000, 0x51caa584, ROM_SAMPLES | BRF_SND        }, // 25
    { "mpr-17570.37",  0x200000, 0xbccd324b, ROM_SAMPLES | BRF_SND        }, // 26

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 27 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 28
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 29 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 30
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 31 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 32

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 33 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 34
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 35
};

STD_ROM_PICK(vf2a)
STD_ROM_FN(vf2a)

struct BurnDriver BurnDrvVf2a = {
    "vf2a", "vf2", NULL, NULL, "1994",
    "Virtua Fighter 2 (Revision A)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, vf2aRomInfo, vf2aRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    Model2AInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Fighter 2

static struct BurnRomInfo vf2oRomDesc[] = {
    { "epr-17568.12",  0x020000, 0xcf5d53d1, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-17569.13",  0x020000, 0x0fb32808, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-17562.14",  0x020000, 0xb893bcef, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-17563.15",  0x020000, 0x3b55f5a8, ROM_I960 | BRF_PRG | BRF_ESS }, //  3

    { "mpr-17560.10",  0x200000, 0xd1389864, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-17561.11",  0x200000, 0xb98d0101, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-17558.8",   0x200000, 0x4b15f5a6, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-17559.9",   0x200000, 0xd3264de6, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-17566.6",   0x200000, 0xfb41ef98, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-17567.7",   0x200000, 0xc3396922, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-17564.4",   0x200000, 0xd8062489, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-17565.5",   0x200000, 0x0517c6e9, ROM_DATA | BRF_PRG | BRF_ESS }, // 11

    { "mpr-17554.16",  0x200000, 0x27896d82, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-17548.20",  0x200000, 0xc95facc2, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-17555.17",  0x200000, 0x4df2810b, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-17549.21",  0x200000, 0xe0bce0e6, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-17556.18",  0x200000, 0x41a47616, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-17550.22",  0x200000, 0xc36ff3f5, ROM_POLY | BRF_GRA           }, // 17

    { "mpr-17553.25",  0x200000, 0x5da1c5d3, ROM_TEX | BRF_GRA            }, // 18 Textures
    { "mpr-17552.24",  0x200000, 0xe91e7427, ROM_TEX | BRF_GRA            }, // 19
    { "mpr-17547.27",  0x200000, 0xbe940431, ROM_TEX | BRF_GRA            }, // 20
    { "mpr-17546.26",  0x200000, 0x042a194b, ROM_TEX | BRF_GRA            }, // 21

    { "epr-17574.30",  0x080000, 0x4d4c3a55, ROM_SCSP | BRF_PRG | BRF_ESS }, // 22 68K Code

    { "mpr-17573.31",  0x200000, 0xe43557fe, ROM_SAMPLES | BRF_SND        }, // 23 Samples
    { "mpr-17572.32",  0x200000, 0x4febecc8, ROM_SAMPLES | BRF_SND        }, // 24
    { "mpr-17571.36",  0x200000, 0x51caa584, ROM_SAMPLES | BRF_SND        }, // 25
    { "mpr-17570.37",  0x200000, 0xbccd324b, ROM_SAMPLES | BRF_SND        }, // 26

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 27 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 28
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 29 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 30
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 31 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 32

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 33 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 34
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 35
};

STD_ROM_PICK(vf2o)
STD_ROM_FN(vf2o)

struct BurnDriver BurnDrvVf2o = {
    "vf2o", "vf2", NULL, NULL, "1994",
    "Virtua Fighter 2\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, vf2oRomInfo, vf2oRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    Model2AInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Rally Championship - Twin/DX (Revision C)

static struct BurnRomInfo srallycRomDesc[] = {
    { "epr-17888c.12",  0x080000, 0x3d6808aa, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17889c.13",  0x080000, 0xf43c7802, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-17746.10",   0x200000, 0x8fe311f4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-17747.11",   0x200000, 0x543593fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-17744.8",    0x200000, 0x71fed098, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-17745.9",    0x200000, 0x8ecca705, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-17884.6",    0x200000, 0x4cfc95e1, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-17885.7",    0x200000, 0xa08d2467, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-17754.28",   0x200000, 0x81a84f67, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-17755.29",   0x200000, 0x2a6e7da4, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "epr-17891.ic12", 0x010000, 0x9a33b437, ROM_DRIVE | BRF_PRG           }, // 10 Drive Board

    { "mpr-17748.16",   0x200000, 0x3148a2b2, ROM_POLY | BRF_GRA            }, // 11 Polygons
    { "mpr-17750.20",   0x200000, 0x232aec29, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-17749.17",   0x200000, 0x0838d184, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-17751.21",   0x200000, 0xed87ac62, ROM_POLY | BRF_GRA            }, // 14

    { "mpr-17753.25",   0x200000, 0x6db0eb36, ROM_TEX | BRF_GRA             }, // 15 Textures
    { "mpr-17752.24",   0x200000, 0xd6aa86ce, ROM_TEX | BRF_GRA             }, // 16

    { "epr-16726.bin",  0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 17 Communication Board

    { "epr-17890a.30",  0x040000, 0x5bac3fa1, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 18 68K Code

    { "mpr-17756.31",   0x200000, 0x7725f111, ROM_SAMPLES | BRF_SND         }, // 19 Samples
    { "mpr-17757.32",   0x200000, 0x1616e649, ROM_SAMPLES | BRF_SND         }, // 20
    { "mpr-17886.36",   0x200000, 0x54a72923, ROM_SAMPLES | BRF_SND         }, // 21
    { "mpr-17887.37",   0x200000, 0x38c31fdd, ROM_SAMPLES | BRF_SND         }, // 22

    { "opr-14742a.45",  0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 23 TGP Tables
    { "opr-14743a.46",  0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 24
    { "opr-14744.58",   0x020000, 0x730ea9e0, BRF_OPT                       }, // 25 1/x table
    { "opr-14745.59",   0x020000, 0x4c934d96, BRF_OPT                       }, // 26
    { "opr-14746.62",   0x020000, 0x2a266cbd, BRF_OPT                       }, // 27 1/sqrt(x) table
    { "opr-14747.63",   0x020000, 0xa4ad5e19, BRF_OPT                       }, // 28

    { "mpr-16310.15",   0x080000, 0xc078a780, BRF_OPT                       }, // 29 Video board (unknown)
    { "mpr-16311.16",   0x080000, 0x452a492b, BRF_OPT                       }, // 30
    { "mpr-16312.14",   0x080000, 0xa25fef5b, BRF_OPT                       }, // 31
};

STD_ROM_PICK(srallyc)
STD_ROM_FN(srallyc)

static INT32 SrallycInit()
{
    board_2a = 1;
    analog_game = 1;
    analog_layout = AN_SRALLY;
    return DrvInit();
}

struct BurnDriver BurnDrvSrallyc = {
    "srallyc", NULL, NULL, NULL, "1995",
    "Sega Rally Championship - Twin/DX (Revision C)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, srallycRomInfo, srallycRomName, NULL, NULL, NULL, NULL, SrallycInputInfo, SrallycDIPInfo,
    SrallycInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Rally Championship - Twin/DX (Revision B)

static struct BurnRomInfo srallycbRomDesc[] = {
    { "epr-17888b.12",  0x080000, 0x95bce0b9, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17889b.13",  0x080000, 0x395c425e, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-17746.10",   0x200000, 0x8fe311f4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-17747.11",   0x200000, 0x543593fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-17744.8",    0x200000, 0x71fed098, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-17745.9",    0x200000, 0x8ecca705, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-17884.6",    0x200000, 0x4cfc95e1, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-17885.7",    0x200000, 0xa08d2467, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-17754.28",   0x200000, 0x81a84f67, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-17755.29",   0x200000, 0x2a6e7da4, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "epr-17891.ic12", 0x010000, 0x9a33b437, ROM_DRIVE | BRF_PRG           }, // 10 Drive Board

    { "mpr-17748.16",   0x200000, 0x3148a2b2, ROM_POLY | BRF_GRA            }, // 11 Polygons
    { "mpr-17750.20",   0x200000, 0x232aec29, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-17749.17",   0x200000, 0x0838d184, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-17751.21",   0x200000, 0xed87ac62, ROM_POLY | BRF_GRA            }, // 14

    { "mpr-17753.25",   0x200000, 0x6db0eb36, ROM_TEX | BRF_GRA             }, // 15 Textures
    { "mpr-17752.24",   0x200000, 0xd6aa86ce, ROM_TEX | BRF_GRA             }, // 16

    { "epr-16726.bin",  0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 17 Communication Board

    { "epr-17890a.30",  0x040000, 0x5bac3fa1, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 18 68K Code

    { "mpr-17756.31",   0x200000, 0x7725f111, ROM_SAMPLES | BRF_SND         }, // 19 Samples
    { "mpr-17757.32",   0x200000, 0x1616e649, ROM_SAMPLES | BRF_SND         }, // 20
    { "mpr-17886.36",   0x200000, 0x54a72923, ROM_SAMPLES | BRF_SND         }, // 21
    { "mpr-17887.37",   0x200000, 0x38c31fdd, ROM_SAMPLES | BRF_SND         }, // 22

    { "opr-14742a.45",  0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 23 TGP Tables
    { "opr-14743a.46",  0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 24
    { "opr-14744.58",   0x020000, 0x730ea9e0, BRF_OPT                       }, // 25 1/x table
    { "opr-14745.59",   0x020000, 0x4c934d96, BRF_OPT                       }, // 26
    { "opr-14746.62",   0x020000, 0x2a266cbd, BRF_OPT                       }, // 27 1/sqrt(x) table
    { "opr-14747.63",   0x020000, 0xa4ad5e19, BRF_OPT                       }, // 28

    { "mpr-16310.15",   0x080000, 0xc078a780, BRF_OPT                       }, // 29 Video board (unknown)
    { "mpr-16311.16",   0x080000, 0x452a492b, BRF_OPT                       }, // 30
    { "mpr-16312.14",   0x080000, 0xa25fef5b, BRF_OPT                       }, // 31
};

STD_ROM_PICK(srallycb)
STD_ROM_FN(srallycb)

struct BurnDriver BurnDrvSrallycb = {
    "srallycb", "srallyc", NULL, NULL, "1995",
    "Sega Rally Championship - Twin/DX (Revision B)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, srallycbRomInfo, srallycbRomName, NULL, NULL, NULL, NULL, SrallycInputInfo, SrallycDIPInfo,
    SrallycInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Rally Championship - Twin/DX (Revision A)

static struct BurnRomInfo srallyccRomDesc[] = {
    { "epr-17888a.12",  0x080000, 0x7f71fe46, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17889a.13",  0x080000, 0x6d99b766, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-17746.10",   0x200000, 0x8fe311f4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-17747.11",   0x200000, 0x543593fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-17744.8",    0x200000, 0x71fed098, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-17745.9",    0x200000, 0x8ecca705, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-17884.6",    0x200000, 0x4cfc95e1, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-17885.7",    0x200000, 0xa08d2467, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-17754.28",   0x200000, 0x81a84f67, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-17755.29",   0x200000, 0x2a6e7da4, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "epr-17891.ic12", 0x010000, 0x9a33b437, ROM_DRIVE | BRF_PRG           }, // 10 Drive Board

    { "mpr-17748.16",   0x200000, 0x3148a2b2, ROM_POLY | BRF_GRA            }, // 11 Polygons
    { "mpr-17750.20",   0x200000, 0x232aec29, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-17749.17",   0x200000, 0x0838d184, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-17751.21",   0x200000, 0xed87ac62, ROM_POLY | BRF_GRA            }, // 14

    { "mpr-17753.25",   0x200000, 0x6db0eb36, ROM_TEX | BRF_GRA             }, // 15 Textures
    { "mpr-17752.24",   0x200000, 0xd6aa86ce, ROM_TEX | BRF_GRA             }, // 16

    { "epr-16726.bin",  0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 17 Communication Board

    { "epr-17890a.30",  0x040000, 0x5bac3fa1, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 18 68K Code

    { "mpr-17756.31",   0x200000, 0x7725f111, ROM_SAMPLES | BRF_SND         }, // 19 Samples
    { "mpr-17757.32",   0x200000, 0x1616e649, ROM_SAMPLES | BRF_SND         }, // 20
    { "mpr-17886.36",   0x200000, 0x54a72923, ROM_SAMPLES | BRF_SND         }, // 21
    { "mpr-17887.37",   0x200000, 0x38c31fdd, ROM_SAMPLES | BRF_SND         }, // 22

    { "opr-14742a.45",  0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 23 TGP Tables
    { "opr-14743a.46",  0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 24
    { "opr-14744.58",   0x020000, 0x730ea9e0, BRF_OPT                       }, // 25 1/x table
    { "opr-14745.59",   0x020000, 0x4c934d96, BRF_OPT                       }, // 26
    { "opr-14746.62",   0x020000, 0x2a266cbd, BRF_OPT                       }, // 27 1/sqrt(x) table
    { "opr-14747.63",   0x020000, 0xa4ad5e19, BRF_OPT                       }, // 28

    { "mpr-16310.15",   0x080000, 0xc078a780, BRF_OPT                       }, // 29 Video board (unknown)
    { "mpr-16311.16",   0x080000, 0x452a492b, BRF_OPT                       }, // 30
    { "mpr-16312.14",   0x080000, 0xa25fef5b, BRF_OPT                       }, // 31
};

STD_ROM_PICK(srallycc)
STD_ROM_FN(srallycc)

struct BurnDriver BurnDrvSrallycc = {
    "srallycc", "srallyc", NULL, NULL, "1995",
    "Sega Rally Championship - Twin/DX (Revision A)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, srallyccRomInfo, srallyccRomName, NULL, NULL, NULL, NULL, SrallycInputInfo, SrallycDIPInfo,
    SrallycInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Rally Championship - DX (Revision A)

static struct BurnRomInfo srallycdxRomDesc[] = {
    { "epr-17760a.12",  0x020000, 0x2c1b996b, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17761a.13",  0x020000, 0x50813f66, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-17746.10",   0x200000, 0x8fe311f4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-17747.11",   0x200000, 0x543593fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-17744.8",    0x200000, 0x71fed098, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-17745.9",    0x200000, 0x8ecca705, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-17764a.6",   0x200000, 0xdcb91e31, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-17765a.7",   0x200000, 0xb657dc48, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-17754.28",   0x200000, 0x81a84f67, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-17755.29",   0x200000, 0x2a6e7da4, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "epr-17182.ic12", 0x010000, 0x08d3db42, ROM_DRIVE | BRF_PRG           }, // 10 Drive Board

    { "mpr-17748.16",   0x200000, 0x3148a2b2, ROM_POLY | BRF_GRA            }, // 11 Polygons
    { "mpr-17750.20",   0x200000, 0x232aec29, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-17749.17",   0x200000, 0x0838d184, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-17751.21",   0x200000, 0xed87ac62, ROM_POLY | BRF_GRA            }, // 14

    { "mpr-17753.25",   0x200000, 0x6db0eb36, ROM_TEX | BRF_GRA             }, // 15 Textures
    { "mpr-17752.24",   0x200000, 0xd6aa86ce, ROM_TEX | BRF_GRA             }, // 16

    { "epr-16726.bin",  0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 17 Communication Board

    { "epr-17763.30",   0x040000, 0xb490028e, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 18 68K Code

    { "mpr-17756.31",   0x200000, 0x7725f111, ROM_SAMPLES | BRF_SND         }, // 19 Samples
    { "mpr-17757.32",   0x200000, 0x1616e649, ROM_SAMPLES | BRF_SND         }, // 20
    { "mpr-17758.36",   0x200000, 0x47e0fa82, ROM_SAMPLES | BRF_SND         }, // 21

    { "opr-14742a.45",  0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 22 TGP Tables
    { "opr-14743a.46",  0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 23
    { "opr-14744.58",   0x020000, 0x730ea9e0, BRF_OPT                       }, // 24 1/x table
    { "opr-14745.59",   0x020000, 0x4c934d96, BRF_OPT                       }, // 25
    { "opr-14746.62",   0x020000, 0x2a266cbd, BRF_OPT                       }, // 26 1/sqrt(x) table
    { "opr-14747.63",   0x020000, 0xa4ad5e19, BRF_OPT                       }, // 27

    { "mpr-16310.15",   0x080000, 0xc078a780, BRF_OPT                       }, // 28 Video board (unknown)
    { "mpr-16311.16",   0x080000, 0x452a492b, BRF_OPT                       }, // 29
    { "mpr-16312.14",   0x080000, 0xa25fef5b, BRF_OPT                       }, // 30
};

STD_ROM_PICK(srallycdx)
STD_ROM_FN(srallycdx)

struct BurnDriver BurnDrvSrallycdx = {
    "srallycdx", "srallyc", NULL, NULL, "1995",
    "Sega Rally Championship - DX (Revision A)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, srallycdxRomInfo, srallycdxRomName, NULL, NULL, NULL, NULL, SrallycInputInfo, SrallycDIPInfo,
    SrallycInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Rally Championship - DX

static struct BurnRomInfo srallycdxaRomDesc[] = {
    { "epr-17760.12",   0x020000, 0x2b5c4321, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-17761.13",   0x020000, 0x50813f66, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-17746.10",   0x200000, 0x8fe311f4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-17747.11",   0x200000, 0x543593fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-17744.8",    0x200000, 0x71fed098, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-17745.9",    0x200000, 0x8ecca705, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-17764.6",    0x100000, 0x68254fcf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-17765.7",    0x100000, 0x81112ea5, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-17754.28",   0x200000, 0x81a84f67, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-17755.29",   0x200000, 0x2a6e7da4, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "epr-17182.ic12", 0x010000, 0x08d3db42, ROM_DRIVE | BRF_PRG           }, // 10 Drive Board

    { "mpr-17748.16",   0x200000, 0x3148a2b2, ROM_POLY | BRF_GRA            }, // 11 Polygons
    { "mpr-17750.20",   0x200000, 0x232aec29, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-17749.17",   0x200000, 0x0838d184, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-17751.21",   0x200000, 0xed87ac62, ROM_POLY | BRF_GRA            }, // 14

    { "mpr-17753.25",   0x200000, 0x6db0eb36, ROM_TEX | BRF_GRA             }, // 15 Textures
    { "mpr-17752.24",   0x200000, 0xd6aa86ce, ROM_TEX | BRF_GRA             }, // 16

    { "epr-16726.bin",  0x020000, 0xc179b8c7, ROM_COMM | BRF_OPT            }, // 17 Communication Board

    { "epr-17763.30",   0x040000, 0xb490028e, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 18 68K Code

    { "mpr-17756.31",   0x200000, 0x7725f111, ROM_SAMPLES | BRF_SND         }, // 19 Samples
    { "mpr-17757.32",   0x200000, 0x1616e649, ROM_SAMPLES | BRF_SND         }, // 20
    { "mpr-17758.36",   0x200000, 0x47e0fa82, ROM_SAMPLES | BRF_SND         }, // 21

    { "opr-14742a.45",  0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 22 TGP Tables
    { "opr-14743a.46",  0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 23
    { "opr-14744.58",   0x020000, 0x730ea9e0, BRF_OPT                       }, // 24 1/x table
    { "opr-14745.59",   0x020000, 0x4c934d96, BRF_OPT                       }, // 25
    { "opr-14746.62",   0x020000, 0x2a266cbd, BRF_OPT                       }, // 26 1/sqrt(x) table
    { "opr-14747.63",   0x020000, 0xa4ad5e19, BRF_OPT                       }, // 27

    { "mpr-16310.15",   0x080000, 0xc078a780, BRF_OPT                       }, // 28 Video board (unknown)
    { "mpr-16311.16",   0x080000, 0x452a492b, BRF_OPT                       }, // 29
    { "mpr-16312.14",   0x080000, 0xa25fef5b, BRF_OPT                       }, // 30
};

STD_ROM_PICK(srallycdxa)
STD_ROM_FN(srallycdxa)

struct BurnDriver BurnDrvSrallycdxa = {
    "srallycdxa", "srallyc", NULL, NULL, "1995",
    "Sega Rally Championship - DX\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, srallycdxaRomInfo, srallycdxaRomName, NULL, NULL, NULL, NULL, SrallycInputInfo, SrallycDIPInfo,
    SrallycInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Cop 2

static struct BurnRomInfo vcop2RomDesc[] = {
    { "epr-18524.12",  0x080000, 0x1858988b, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-18525.13",  0x080000, 0x0c13df3f, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-18518.14",  0x080000, 0x7842951b, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-18519.15",  0x080000, 0x31a30edc, ROM_I960 | BRF_PRG | BRF_ESS }, //  3

    { "mpr-18516.10",  0x200000, 0xa3928ff0, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-18517.11",  0x200000, 0x4bd73da4, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-18514.8",   0x200000, 0x791283c5, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-18515.9",   0x200000, 0x6ba1ffec, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-18522.6",   0x200000, 0x61d18536, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-18523.7",   0x200000, 0x61d08dc4, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "epr-18520.4",   0x080000, 0x1d4ec5e8, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "epr-18521.5",   0x080000, 0xb8b3781c, ROM_DATA | BRF_PRG | BRF_ESS }, // 11

    { "mpr-18513.16",  0x200000, 0x777a3633, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-18510.20",  0x200000, 0xe83de997, ROM_POLY | BRF_GRA           }, // 13

    { "mpr-18512.25",  0x200000, 0xd9bc7e71, ROM_TEX | BRF_GRA            }, // 14 Textures
    { "mpr-18511.24",  0x200000, 0xcae77a4f, ROM_TEX | BRF_GRA            }, // 15

    { "epr-18530.30",  0x080000, 0xac9c8357, ROM_SCSP | BRF_PRG | BRF_ESS }, // 16 68K Code

    { "mpr-18529.31",  0x200000, 0xf76715b1, ROM_SAMPLES | BRF_SND        }, // 17 Samples
    { "mpr-18528.32",  0x200000, 0x287a2f9a, ROM_SAMPLES | BRF_SND        }, // 18
    { "mpr-18527.36",  0x200000, 0xe6a49314, ROM_SAMPLES | BRF_SND        }, // 19
    { "mpr-18526.37",  0x200000, 0x6516d9b5, ROM_SAMPLES | BRF_SND        }, // 20

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 21 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 22
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 23 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 24
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 25 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 26

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 27 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 28
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 29
};

STD_ROM_PICK(vcop2)
STD_ROM_FN(vcop2)

static INT32 Vcop2Init()
{
    board_2a = 1;
    gun_game = 2;
    data_mirror = 1;
    tex_size = 0x400000;
    return DrvInit();
}

struct BurnDriver BurnDrvVcop2 = {
    "vcop2", NULL, NULL, NULL, "1995",
    "Virtua Cop 2\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, vcop2RomInfo, vcop2RomName, NULL, NULL, NULL, NULL, Vcop2InputInfo, Vcop2DIPInfo,
    Vcop2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Desert Tank

static struct BurnRomInfo desertRomDesc[] = {
    { "epr-16976.12",  0x020000, 0xd036dff0, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-16977.13",  0x020000, 0xe91194bd, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-16970.14",  0x020000, 0x4ea12d1f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-16971.15",  0x020000, 0xd630b220, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3

    { "mpr-16974.10",  0x200000, 0x2ab491c5, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-16975.11",  0x200000, 0xe24fe7d3, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-16972.8",   0x200000, 0x23e53748, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-16973.9",   0x200000, 0x77d6f509, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-16978.6",   0x080000, 0x38b3e574, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "epr-16979.7",   0x080000, 0xc314eb8b, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9

    { "epr-16981.28",  0x080000, 0xae847571, ROM_COPRO | BRF_PRG | BRF_ESS }, // 10 Copro Data
    { "epr-16980.29",  0x080000, 0x5239b864, ROM_COPRO | BRF_PRG | BRF_ESS }, // 11

    { "mpr-16968.16",  0x200000, 0x4a16f465, ROM_POLY | BRF_GRA            }, // 12 Polygons
    { "mpr-16964.20",  0x200000, 0xd4a769b6, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-16969.17",  0x200000, 0x887380ac, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-16965.21",  0x200000, 0x9ba7645f, ROM_POLY | BRF_GRA            }, // 15

    { "mpr-16967.25",  0x200000, 0xb8b84c9d, ROM_TEX | BRF_GRA             }, // 16 Textures
    { "mpr-16966.24",  0x200000, 0x7484efe9, ROM_TEX | BRF_GRA             }, // 17

    { "epr-16985.7",   0x020000, 0x8c4d9056, ROM_M1SND | BRF_PRG | BRF_ESS }, // 18 68K Code

    { "mpr-16986.32",  0x200000, 0x559612f9, ROM_MPCM0 | BRF_SND           }, // 19 MultiPCM #1 Samples
    { "mpr-16988.4",   0x200000, 0xbc705875, ROM_MPCM1 | BRF_SND           }, // 20 MultiPCM #2 Samples
    { "mpr-16989.5",   0x200000, 0x1b616b31, ROM_MPCM1 | BRF_SND           }, // 21

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 22 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 23
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                       }, // 24 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                       }, // 25
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                       }, // 26 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                       }, // 27
};

STDROMPICKEXT(desert, desert, model1io)
STD_ROM_FN(desert)

static INT32 DesertInit()
{
    analog_layout = AN_DESERT;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvDesert = {
    "desert", NULL, "model1io", NULL, "1994",
    "Desert Tank\0", NULL, "Sega / Martin Marietta", "Model 2",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, desertRomInfo, desertRomName, NULL, NULL, NULL, NULL, DesertInputInfo, DaytonaDIPInfo,
    DesertInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Manx TT Superbike - DX/Twin (Revision D)

static struct BurnRomInfo manxttRomDesc[] = {
    { "epr-18822d.12",   0x020000, 0x4f435990, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-18823d.13",   0x020000, 0xb8eddb5c, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "epr-18824d.14",   0x020000, 0xaca9f61f, ROM_I960 | BRF_PRG | BRF_ESS   }, //  2
    { "epr-18825d.15",   0x020000, 0x5a1d7799, ROM_I960 | BRF_PRG | BRF_ESS   }, //  3

    { "mpr-18751.10",    0x200000, 0x773ad43d, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4 Main Data
    { "mpr-18752.11",    0x200000, 0x4da3719e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-18749.8",     0x200000, 0xc3fe0eea, ROM_DATA | BRF_PRG | BRF_ESS   }, //  6
    { "mpr-18750.9",     0x200000, 0x40b55494, ROM_DATA | BRF_PRG | BRF_ESS   }, //  7
    { "mpr-18747.6",     0x200000, 0xa65ec1e8, ROM_DATA | BRF_PRG | BRF_ESS   }, //  8
    { "mpr-18748.7",     0x200000, 0x375e3748, ROM_DATA | BRF_PRG | BRF_ESS   }, //  9
    { "epr-18862.4",     0x080000, 0x9adc3a30, ROM_DATA | BRF_PRG | BRF_ESS   }, // 10
    { "epr-18863.5",     0x080000, 0x603742e9, ROM_DATA | BRF_PRG | BRF_ESS   }, // 11

    { "mpr-18761.28",    0x200000, 0x4e39ec05, ROM_COPRO | BRF_PRG | BRF_ESS  }, // 12 Copro Data
    { "mpr-18762.29",    0x200000, 0x4ab165d8, ROM_COPRO | BRF_PRG | BRF_ESS  }, // 13

    { "mpr-18753.16",    0x200000, 0x33ddaa0d, ROM_POLY | BRF_GRA             }, // 14 Polygons
    { "mpr-18756.20",    0x200000, 0x28713617, ROM_POLY | BRF_GRA             }, // 15
    { "mpr-18754.17",    0x200000, 0x09aabde5, ROM_POLY | BRF_GRA             }, // 16
    { "mpr-18757.21",    0x200000, 0x25fc92e9, ROM_POLY | BRF_GRA             }, // 17
    { "mpr-18755.18",    0x200000, 0xbf094d9e, ROM_POLY | BRF_GRA             }, // 18
    { "mpr-18758.22",    0x200000, 0x1b5473d0, ROM_POLY | BRF_GRA             }, // 19

    { "mpr-18760.25",    0x200000, 0x4e3a4a89, ROM_TEX | BRF_GRA              }, // 20 Textures
    { "mpr-18759.24",    0x200000, 0x278d8742, ROM_TEX | BRF_GRA              }, // 21

    { "epr-18643a.7",    0x020000, 0xb5e048ec, ROM_COMM | BRF_OPT             }, // 22 Communication Board

    { "epr-18924a.30",   0x040000, 0xad6f40ec, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 23 68K Code

    { "mpr-18763.31",    0x200000, 0x1bcb2283, ROM_SAMPLES | BRF_SND          }, // 24 Samples
    { "mpr-18764.32",    0x200000, 0x0dc6a860, ROM_SAMPLES | BRF_SND          }, // 25
    { "mpr-18765.36",    0x200000, 0xca4a803c, ROM_SAMPLES | BRF_SND          }, // 26
    { "mpr-18766.37",    0x200000, 0xe41892ea, ROM_SAMPLES | BRF_SND          }, // 27

    { "epr-18742.7",     0x020000, 0x1b78da74, ROM_M1SND | BRF_PRG | BRF_ESS  }, // 28 Model 1 Sound Board 68K Code

    { "mpr-18743.32",    0x200000, 0x17e84e15, ROM_MPCM0 | BRF_SND            }, // 29 MultiPCM Samples

    { "manxtt_dx_nvran", 0x000080, 0xb22787a3, ROM_EEPROM | BRF_PRG | BRF_ESS }, // 30 EEPROM (DX cabinet)

    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS    }, // 31 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS    }, // 32
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                        }, // 33 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                        }, // 34
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                        }, // 35 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                        }, // 36

    { "mpr-16310.15",    0x080000, 0xc078a780, BRF_OPT                        }, // 37 Video board (unknown)
    { "mpr-16311.16",    0x080000, 0x452a492b, BRF_OPT                        }, // 38
    { "mpr-16312.14",    0x080000, 0xa25fef5b, BRF_OPT                        }, // 39
};

STD_ROM_PICK(manxtt)
STD_ROM_FN(manxtt)

static INT32 ManxttInit()
{
    board_2a = 1;
    m1snd_2a = 1;
    motion_board = 1;
    analog_layout = AN_BIKE;
    data_mirror = 1;
    tex_size = 0x400000;
    return DrvInit();
}

struct BurnDriver BurnDrvManxtt = {
    "manxtt", NULL, NULL, NULL, "1995",
    "Manx TT Superbike - DX/Twin (Revision D)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, manxttRomInfo, manxttRomName, NULL, NULL, NULL, NULL, ManxttInputInfo, Model2ASwDIPInfo,
    ManxttInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Manx TT Superbike - DX

static struct BurnRomInfo manxttdxRomDesc[] = {
    { "epr-18744.12",  0x020000, 0xd19ca47f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18745.13",  0x020000, 0xd122ad18, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-18784.14",  0x020000, 0x2f9909bc, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-18785.15",  0x020000, 0xec9c4295, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3

    { "mpr-18751.10",  0x200000, 0x773ad43d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-18752.11",  0x200000, 0x4da3719e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-18749.8",   0x200000, 0xc3fe0eea, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-18750.9",   0x200000, 0x40b55494, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-18747.6",   0x200000, 0xa65ec1e8, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "mpr-18748.7",   0x200000, 0x375e3748, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9
    { "epr-18786.4",   0x080000, 0x4219e7dc, ROM_DATA | BRF_PRG | BRF_ESS  }, // 10
    { "epr-18787.5",   0x080000, 0x67a92cd3, ROM_DATA | BRF_PRG | BRF_ESS  }, // 11

    { "mpr-18761.28",  0x200000, 0x4e39ec05, ROM_COPRO | BRF_PRG | BRF_ESS }, // 12 Copro Data
    { "mpr-18762.29",  0x200000, 0x4ab165d8, ROM_COPRO | BRF_PRG | BRF_ESS }, // 13

    { "mpr-18753.16",  0x200000, 0x33ddaa0d, ROM_POLY | BRF_GRA            }, // 14 Polygons
    { "mpr-18756.20",  0x200000, 0x28713617, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-18754.17",  0x200000, 0x09aabde5, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-18757.21",  0x200000, 0x25fc92e9, ROM_POLY | BRF_GRA            }, // 17
    { "mpr-18755.18",  0x200000, 0xbf094d9e, ROM_POLY | BRF_GRA            }, // 18
    { "mpr-18758.22",  0x200000, 0x1b5473d0, ROM_POLY | BRF_GRA            }, // 19

    { "mpr-18760.25",  0x200000, 0x4e3a4a89, ROM_TEX | BRF_GRA             }, // 20 Textures
    { "mpr-18759.24",  0x200000, 0x278d8742, ROM_TEX | BRF_GRA             }, // 21

    { "epr-18643.7",   0x020000, 0x7166fca7, ROM_COMM | BRF_OPT            }, // 22 Communication Board

    { "epr-18746.30",  0x040000, 0xd7e21774, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 23 68K Code

    { "mpr-18763.31",  0x200000, 0x1bcb2283, ROM_SAMPLES | BRF_SND         }, // 24 Samples
    { "mpr-18764.32",  0x200000, 0x0dc6a860, ROM_SAMPLES | BRF_SND         }, // 25
    { "mpr-18765.36",  0x200000, 0xca4a803c, ROM_SAMPLES | BRF_SND         }, // 26
    { "mpr-18766.37",  0x200000, 0xe41892ea, ROM_SAMPLES | BRF_SND         }, // 27

    { "epr-18742.7",   0x020000, 0x1b78da74, ROM_M1SND | BRF_PRG | BRF_ESS }, // 28 Model 1 Sound Board 68K Code

    { "mpr-18743.32",  0x200000, 0x17e84e15, ROM_MPCM0 | BRF_SND           }, // 29 MultiPCM Samples

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 30 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 31
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                       }, // 32 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                       }, // 33
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                       }, // 34 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                       }, // 35

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                       }, // 36 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                       }, // 37
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                       }, // 38
};

STD_ROM_PICK(manxttdx)
STD_ROM_FN(manxttdx)

struct BurnDriver BurnDrvManxttdx = {
    "manxttdx", "manxtt", NULL, NULL, "1995",
    "Manx TT Superbike - DX\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, manxttdxRomInfo, manxttdxRomName, NULL, NULL, NULL, NULL, ManxttInputInfo, Model2ASwDIPInfo,
    ManxttInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Manx TT Superbike - Twin (Revision C)

static struct BurnRomInfo manxttcRomDesc[] = {
    { "epr-18822c.12",      0x020000, 0xc7b3e45a, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-18823c.13",      0x020000, 0x6b0c1dfb, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "epr-18824c.14",      0x020000, 0x352bb817, ROM_I960 | BRF_PRG | BRF_ESS   }, //  2
    { "epr-18825c.15",      0x020000, 0xf88b036c, ROM_I960 | BRF_PRG | BRF_ESS   }, //  3

    { "mpr-18751.10",       0x200000, 0x773ad43d, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4 Main Data
    { "mpr-18752.11",       0x200000, 0x4da3719e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-18749.8",        0x200000, 0xc3fe0eea, ROM_DATA | BRF_PRG | BRF_ESS   }, //  6
    { "mpr-18750.9",        0x200000, 0x40b55494, ROM_DATA | BRF_PRG | BRF_ESS   }, //  7
    { "mpr-18747.6",        0x200000, 0xa65ec1e8, ROM_DATA | BRF_PRG | BRF_ESS   }, //  8
    { "mpr-18748.7",        0x200000, 0x375e3748, ROM_DATA | BRF_PRG | BRF_ESS   }, //  9
    { "epr-18862.4",        0x080000, 0x9adc3a30, ROM_DATA | BRF_PRG | BRF_ESS   }, // 10
    { "epr-18863.5",        0x080000, 0x603742e9, ROM_DATA | BRF_PRG | BRF_ESS   }, // 11

    { "mpr-18761.28",       0x200000, 0x4e39ec05, ROM_COPRO | BRF_PRG | BRF_ESS  }, // 12 Copro Data
    { "mpr-18762.29",       0x200000, 0x4ab165d8, ROM_COPRO | BRF_PRG | BRF_ESS  }, // 13

    { "mpr-18753.16",       0x200000, 0x33ddaa0d, ROM_POLY | BRF_GRA             }, // 14 Polygons
    { "mpr-18756.20",       0x200000, 0x28713617, ROM_POLY | BRF_GRA             }, // 15
    { "mpr-18754.17",       0x200000, 0x09aabde5, ROM_POLY | BRF_GRA             }, // 16
    { "mpr-18757.21",       0x200000, 0x25fc92e9, ROM_POLY | BRF_GRA             }, // 17
    { "mpr-18755.18",       0x200000, 0xbf094d9e, ROM_POLY | BRF_GRA             }, // 18
    { "mpr-18758.22",       0x200000, 0x1b5473d0, ROM_POLY | BRF_GRA             }, // 19

    { "mpr-18760.25",       0x200000, 0x4e3a4a89, ROM_TEX | BRF_GRA              }, // 20 Textures
    { "mpr-18759.24",       0x200000, 0x278d8742, ROM_TEX | BRF_GRA              }, // 21

    { "epr-18643.7",        0x020000, 0x7166fca7, ROM_COMM | BRF_OPT             }, // 22 Communication Board

    { "epr-18826.30",       0x040000, 0xed9fe4c1, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 23 68K Code

    { "mpr-18827.31",       0x200000, 0x58d78ca1, ROM_SAMPLES | BRF_SND          }, // 24 Samples
    { "mpr-18764.32",       0x200000, 0x0dc6a860, ROM_SAMPLES | BRF_SND          }, // 25
    { "mpr-18765.36",       0x200000, 0xca4a803c, ROM_SAMPLES | BRF_SND          }, // 26
    { "mpr-18766.37",       0x200000, 0xe41892ea, ROM_SAMPLES | BRF_SND          }, // 27

    { "manxttc_twin_nvran", 0x000080, 0xf3be38fe, ROM_EEPROM | BRF_PRG | BRF_ESS }, // 28 EEPROM (Twin cabinet)

    { "opr-14742a.45",      0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS    }, // 29 TGP Tables
    { "opr-14743a.46",      0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS    }, // 30
    { "opr-14744.58",       0x020000, 0x730ea9e0, BRF_OPT                        }, // 31 1/x table
    { "opr-14745.59",       0x020000, 0x4c934d96, BRF_OPT                        }, // 32
    { "opr-14746.62",       0x020000, 0x2a266cbd, BRF_OPT                        }, // 33 1/sqrt(x) table
    { "opr-14747.63",       0x020000, 0xa4ad5e19, BRF_OPT                        }, // 34

    { "mpr-16310.15",       0x080000, 0xc078a780, BRF_OPT                        }, // 35 Video board (unknown)
    { "mpr-16311.16",       0x080000, 0x452a492b, BRF_OPT                        }, // 36
    { "mpr-16312.14",       0x080000, 0xa25fef5b, BRF_OPT                        }, // 37
};

STD_ROM_PICK(manxttc)
STD_ROM_FN(manxttc)

static INT32 ManxttcInit()
{
    board_2a = 1;
    motion_board = 1;
    analog_layout = AN_BIKE;
    data_mirror = 1;
    tex_size = 0x400000;
    return DrvInit();
}

struct BurnDriver BurnDrvManxttc = {
    "manxttc", "manxtt", NULL, NULL, "1995",
    "Manx TT Superbike - Twin (Revision C)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, manxttcRomInfo, manxttcRomName, NULL, NULL, NULL, NULL, ManxttInputInfo, Model2ASwDIPInfo,
    ManxttcInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Motor Raid - Twin

static struct BurnRomInfo motoraidRomDesc[] = {
    { "epr-20007.12",  0x080000, 0xf040c108, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-20008.13",  0x080000, 0x78976e1a, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-20019.10",  0x400000, 0x49053727, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-20020.11",  0x400000, 0xcc5ddb15, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-20017.8",   0x400000, 0x4e206acd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-20018.9",   0x400000, 0xe7ed0e85, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-20015.6",   0x400000, 0x23427339, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-20016.7",   0x400000, 0xc99a83f4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-20013.4",   0x080000, 0xa4478f52, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "epr-20014.5",   0x080000, 0x1aa541be, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9

    { "epr-20011.28",  0x100000, 0x794c026c, ROM_COPRO | BRF_PRG | BRF_ESS }, // 10 Copro Data
    { "epr-20012.29",  0x100000, 0xf53db4e3, ROM_COPRO | BRF_PRG | BRF_ESS }, // 11

    { "mpr-20023.16",  0x400000, 0x016be8d6, ROM_POLY | BRF_GRA            }, // 12 Polygons
    { "mpr-20026.20",  0x400000, 0x20044a30, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-20024.17",  0x400000, 0x62fd2d5b, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-20027.21",  0x400000, 0xb2504ea6, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-20025.18",  0x400000, 0xd4ecd0be, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-20028.22",  0x400000, 0x3147e0e1, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-20022.25",  0x400000, 0x9e47b3c2, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-20021.24",  0x400000, 0x3cbf36cb, ROM_TEX | BRF_GRA             }, // 19

    { "epr-20029.30",  0x080000, 0x927d31b9, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 20 68K Code

    { "mpr-20030.31",  0x200000, 0xb70ab686, ROM_SAMPLES | BRF_SND         }, // 21 Samples
    { "mpr-20031.32",  0x200000, 0x84da70e4, ROM_SAMPLES | BRF_SND         }, // 22
    { "mpr-20032.36",  0x200000, 0x15516d35, ROM_SAMPLES | BRF_SND         }, // 23
    { "mpr-20033.37",  0x200000, 0x8c8ed187, ROM_SAMPLES | BRF_SND         }, // 24

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 25 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 26
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                       }, // 27 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                       }, // 28
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                       }, // 29 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                       }, // 30

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                       }, // 31 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                       }, // 32
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                       }, // 33
};

STD_ROM_PICK(motoraid)
STD_ROM_FN(motoraid)

static INT32 MotoraidInit()
{
    board_2a = 1;
    tex_fill = 0xff;
    analog_layout = AN_BIKE;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvMotoraid = {
    "motoraid", NULL, NULL, NULL, "1997",
    "Motor Raid - Twin\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, motoraidRomInfo, motoraidRomName, NULL, NULL, NULL, NULL, MotoraidInputInfo, Model2ASwDIPInfo,
    MotoraidInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Motor Raid - Twin/DX

static struct BurnRomInfo motoraiddxRomDesc[] = {
    { "epr-20213.12",  0x080000, 0x1ad291e5, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-20214.13",  0x080000, 0x12d8b1c2, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-20019.10",  0x400000, 0x49053727, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-20020.11",  0x400000, 0xcc5ddb15, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-20017.8",   0x400000, 0x4e206acd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-20018.9",   0x400000, 0xe7ed0e85, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-20015.6",   0x400000, 0x23427339, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-20016.7",   0x400000, 0xc99a83f4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-20215.4",   0x080000, 0x19249d40, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "epr-20216.5",   0x080000, 0xec963b8d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9

    { "epr-20011.28",  0x100000, 0x794c026c, ROM_COPRO | BRF_PRG | BRF_ESS }, // 10 Copro Data
    { "epr-20012.29",  0x100000, 0xf53db4e3, ROM_COPRO | BRF_PRG | BRF_ESS }, // 11

    { "mpr-20023.16",  0x400000, 0x016be8d6, ROM_POLY | BRF_GRA            }, // 12 Polygons
    { "mpr-20026.20",  0x400000, 0x20044a30, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-20024.17",  0x400000, 0x62fd2d5b, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-20027.21",  0x400000, 0xb2504ea6, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-20025.18",  0x400000, 0xd4ecd0be, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-20028.22",  0x400000, 0x3147e0e1, ROM_POLY | BRF_GRA            }, // 17

    { "mpr-20022.25",  0x400000, 0x9e47b3c2, ROM_TEX | BRF_GRA             }, // 18 Textures
    { "mpr-20021.24",  0x400000, 0x3cbf36cb, ROM_TEX | BRF_GRA             }, // 19

    { "epr-20222.30",  0x080000, 0x079d28e6, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 20 68K Code

    { "mpr-20030.31",  0x200000, 0xb70ab686, ROM_SAMPLES | BRF_SND         }, // 21 Samples
    { "mpr-20031.32",  0x200000, 0x84da70e4, ROM_SAMPLES | BRF_SND         }, // 22
    { "mpr-20032.36",  0x200000, 0x15516d35, ROM_SAMPLES | BRF_SND         }, // 23
    { "mpr-20033.37",  0x200000, 0x8c8ed187, ROM_SAMPLES | BRF_SND         }, // 24

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 25 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 26
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                       }, // 27 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                       }, // 28
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                       }, // 29 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                       }, // 30

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                       }, // 31 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                       }, // 32
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                       }, // 33
    { "epr-18643a.7",  0x020000, 0xb5e048ec, ROM_COMM | BRF_OPT            }, // 34 Communication Board
};

STD_ROM_PICK(motoraiddx)
STD_ROM_FN(motoraiddx)

static INT32 MotoraiddxInit()
{
    board_2a = 1;
    motion_board = 2;
    tex_fill = 0xff;
    analog_layout = AN_BIKE;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvMotoraiddx = {
    "motoraiddx", "motoraid", NULL, NULL, "1997",
    "Motor Raid - Twin/DX\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, motoraiddxRomInfo, motoraiddxRomName, NULL, NULL, NULL, NULL, MotoraidInputInfo, Model2ASwDIPInfo,
    MotoraiddxInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sky Target

static struct BurnRomInfo skytargtRomDesc[] = {
    { "epr-18406.12",  0x080000, 0xfde9c00a, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18407.13",  0x080000, 0x35f8b529, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1

    { "mpr-18415.10",  0x400000, 0xd7a1bbd7, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-18416.11",  0x400000, 0xb77c9243, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18417.8",   0x400000, 0xa0d03f63, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-18418.9",   0x400000, 0xc7a6f97f, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-18404.6",   0x080000, 0xf1407ec4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-18405.7",   0x080000, 0x00b40f9e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7

    { "mpr-18420.28",  0x200000, 0x92b87817, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-18419.29",  0x200000, 0x74542d87, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9

    { "mpr-18413.16",  0x400000, 0x1c4d416c, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18409.20",  0x400000, 0x666037ef, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18414.17",  0x400000, 0x858885ba, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18410.21",  0x400000, 0xb821a695, ROM_POLY | BRF_GRA            }, // 13

    { "mpr-18412.25",  0x400000, 0x4db52f8b, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18411.24",  0x400000, 0x9c2dc40c, ROM_TEX | BRF_GRA             }, // 15

    { "epr-18408.30",  0x080000, 0x6deb9657, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 16 68K Code

    { "mpr-18424.31",  0x200000, 0x590a4338, ROM_SAMPLES | BRF_SND         }, // 17 Samples
    { "mpr-18423.32",  0x200000, 0xc356d765, ROM_SAMPLES | BRF_SND         }, // 18
    { "mpr-18422.36",  0x200000, 0xb4f3cea6, ROM_SAMPLES | BRF_SND         }, // 19
    { "mpr-18421.37",  0x200000, 0x00522390, ROM_SAMPLES | BRF_SND         }, // 20

    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS   }, // 21 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS   }, // 22
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                       }, // 23 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                       }, // 24
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                       }, // 25 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                       }, // 26

    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                       }, // 27 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                       }, // 28
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                       }, // 29
};

STD_ROM_PICK(skytargt)
STD_ROM_FN(skytargt)

static INT32 SkytargtInit()
{
    board_2a = 1;
    tex_fill = 0xff;
    analog_layout = AN_SKYTARGET;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvSkytargt = {
    "skytargt", NULL, NULL, NULL, "1995",
    "Sky Target\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, skytargtRomInfo, skytargtRomName, NULL, NULL, NULL, NULL, SkytargtInputInfo, Model2ASwDIPInfo,
    SkytargtInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Fighting Vipers (Revision D)

static struct BurnRomInfo fvipersRomDesc[] = {
    { "epr-18606d.15", 0x020000, 0x7334de7d, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  0 i960 Code
    { "epr-18607d.16", 0x020000, 0x700d2ade, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  1
    { "epr-18604d.13", 0x020000, 0x704fdfcf, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  2
    { "epr-18605d.14", 0x020000, 0x7dddf81f, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  3

    { "mpr-18614.11",  0x400000, 0x0ebc899f, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  4 Main Data
    { "mpr-18615.12",  0x400000, 0x018abdb7, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  5
    { "mpr-18612.9",   0x400000, 0x1f174cd1, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  6
    { "mpr-18613.10",  0x400000, 0xf057cdf2, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  7
    { "epr-18610d.7",  0x080000, 0xa1871703, ROM_DATA | ROM_AT(0x1000000) | BRF_PRG | BRF_ESS }, //  8
    { "epr-18611d.8",  0x080000, 0x39a75fee, ROM_DATA | ROM_AT(0x1000000) | BRF_PRG | BRF_ESS }, //  9
    { "epr-18608d.5",  0x080000, 0x5bc11881, ROM_DATA | ROM_AT(0x1800000) | BRF_PRG | BRF_ESS }, // 10
    { "epr-18609d.6",  0x080000, 0xcd426035, ROM_DATA | ROM_AT(0x1800000) | BRF_PRG | BRF_ESS }, // 11

    { "mpr-18622.29",  0x200000, 0xc74d99e3, ROM_COPRO | BRF_PRG | BRF_ESS                    }, // 12 Copro Data
    { "mpr-18623.30",  0x200000, 0x746ae931, ROM_COPRO | BRF_PRG | BRF_ESS                    }, // 13

    { "mpr-18616.17",  0x200000, 0x15a239be, ROM_POLY | BRF_GRA                               }, // 14 Polygons
    { "mpr-18619.21",  0x200000, 0x9d5e8e2b, ROM_POLY | BRF_GRA                               }, // 15
    { "mpr-18617.18",  0x200000, 0xa62cab7d, ROM_POLY | BRF_GRA                               }, // 16
    { "mpr-18620.22",  0x200000, 0x4d432afd, ROM_POLY | BRF_GRA                               }, // 17
    { "mpr-18618.19",  0x200000, 0xadab589f, ROM_POLY | BRF_GRA                               }, // 18
    { "mpr-18621.23",  0x200000, 0xf5eeaa95, ROM_POLY | BRF_GRA                               }, // 19

    { "mpr-18626.27",  0x200000, 0x9df0a961, ROM_TEX | BRF_GRA                                }, // 20 Textures
    { "mpr-18624.25",  0x200000, 0x1d74433e, ROM_TEX | BRF_GRA                                }, // 21
    { "mpr-18627.28",  0x200000, 0x946175a0, ROM_TEX | BRF_GRA                                }, // 22
    { "mpr-18625.26",  0x200000, 0x182fd572, ROM_TEX | BRF_GRA                                }, // 23

    { "epr-18628.31",  0x080000, 0xaa7dd79f, ROM_SCSP | BRF_PRG | BRF_ESS                     }, // 24 68K Code

    { "mpr-18629.32",  0x200000, 0x5d0006cc, ROM_SAMPLES | BRF_SND                            }, // 25 Samples
    { "mpr-18630.33",  0x200000, 0x9d405615, ROM_SAMPLES | BRF_SND                            }, // 26
    { "mpr-18631.34",  0x200000, 0x9dae5b45, ROM_SAMPLES | BRF_SND                            }, // 27
    { "mpr-18632.35",  0x200000, 0x39da6805, ROM_SAMPLES | BRF_SND                            }, // 28
};

STD_ROM_PICK(fvipers)
STD_ROM_FN(fvipers)

static INT32 FvipersInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    return DrvInit();
}

struct BurnDriver BurnDrvFvipers = {
    "fvipers", NULL, NULL, NULL, "1995",
    "Fighting Vipers (Revision D)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, fvipersRomInfo, fvipersRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    FvipersInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Fighting Vipers (Revision A)

static struct BurnRomInfo fvipersaRomDesc[] = {
    { "epr-18606a.15", 0x020000, 0x5fc2fb9f, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  0 i960 Code
    { "epr-18607a.16", 0x020000, 0x686796ea, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  1
    { "epr-18604a.13", 0x020000, 0x90f2e5cb, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  2
    { "epr-18605a.14", 0x020000, 0x50d87a6b, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  3

    { "mpr-18614.11",  0x400000, 0x0ebc899f, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  4 Main Data
    { "mpr-18615.12",  0x400000, 0x018abdb7, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  5
    { "mpr-18612.9",   0x400000, 0x1f174cd1, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  6
    { "mpr-18613.10",  0x400000, 0xf057cdf2, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  7
    { "epr-18610a.7",  0x080000, 0xd65408a0, ROM_DATA | ROM_AT(0x1000000) | BRF_PRG | BRF_ESS }, //  8
    { "epr-18611a.8",  0x080000, 0xd1b0194c, ROM_DATA | ROM_AT(0x1000000) | BRF_PRG | BRF_ESS }, //  9
    { "epr-18608a.5",  0x080000, 0xdd082af6, ROM_DATA | ROM_AT(0x1800000) | BRF_PRG | BRF_ESS }, // 10
    { "epr-18609a.6",  0x080000, 0x3f69b77c, ROM_DATA | ROM_AT(0x1800000) | BRF_PRG | BRF_ESS }, // 11

    { "mpr-18622.29",  0x200000, 0xc74d99e3, ROM_COPRO | BRF_PRG | BRF_ESS                    }, // 12 Copro Data
    { "mpr-18623.30",  0x200000, 0x746ae931, ROM_COPRO | BRF_PRG | BRF_ESS                    }, // 13

    { "mpr-18616.17",  0x200000, 0x15a239be, ROM_POLY | BRF_GRA                               }, // 14 Polygons
    { "mpr-18619.21",  0x200000, 0x9d5e8e2b, ROM_POLY | BRF_GRA                               }, // 15
    { "mpr-18617.18",  0x200000, 0xa62cab7d, ROM_POLY | BRF_GRA                               }, // 16
    { "mpr-18620.22",  0x200000, 0x4d432afd, ROM_POLY | BRF_GRA                               }, // 17
    { "mpr-18618.19",  0x200000, 0xadab589f, ROM_POLY | BRF_GRA                               }, // 18
    { "mpr-18621.23",  0x200000, 0xf5eeaa95, ROM_POLY | BRF_GRA                               }, // 19

    { "mpr-18626.27",  0x200000, 0x9df0a961, ROM_TEX | BRF_GRA                                }, // 20 Textures
    { "mpr-18624.25",  0x200000, 0x1d74433e, ROM_TEX | BRF_GRA                                }, // 21
    { "mpr-18627.28",  0x200000, 0x946175a0, ROM_TEX | BRF_GRA                                }, // 22
    { "mpr-18625.26",  0x200000, 0x182fd572, ROM_TEX | BRF_GRA                                }, // 23

    { "epr-18628.31",  0x080000, 0xaa7dd79f, ROM_SCSP | BRF_PRG | BRF_ESS                     }, // 24 68K Code

    { "mpr-18629.32",  0x200000, 0x5d0006cc, ROM_SAMPLES | BRF_SND                            }, // 25 Samples
    { "mpr-18630.33",  0x200000, 0x9d405615, ROM_SAMPLES | BRF_SND                            }, // 26
    { "mpr-18631.34",  0x200000, 0x9dae5b45, ROM_SAMPLES | BRF_SND                            }, // 27
    { "mpr-18632.35",  0x200000, 0x39da6805, ROM_SAMPLES | BRF_SND                            }, // 28
};

STD_ROM_PICK(fvipersa)
STD_ROM_FN(fvipersa)

struct BurnDriver BurnDrvFvipersa = {
    "fvipersa", "fvipers", NULL, NULL, "1995",
    "Fighting Vipers (Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, fvipersaRomInfo, fvipersaRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    FvipersInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Fighting Vipers (Revision B)

static struct BurnRomInfo fvipersbRomDesc[] = {
    { "epr-18606b.15", 0x020000, 0x3b6d1697, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  0 i960 Code
    { "epr-18607b.16", 0x020000, 0x2e6c2d91, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  1
    { "epr-18604b.13", 0x020000, 0xe4af1048, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  2
    { "epr-18605b.14", 0x020000, 0x78a6668f, ROM_I960 | BRF_PRG | BRF_ESS                     }, //  3

    { "mpr-18614.11",  0x400000, 0x0ebc899f, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  4 Main Data
    { "mpr-18615.12",  0x400000, 0x018abdb7, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  5
    { "mpr-18612.9",   0x400000, 0x1f174cd1, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  6
    { "mpr-18613.10",  0x400000, 0xf057cdf2, ROM_DATA | BRF_PRG | BRF_ESS                     }, //  7
    { "epr-18610b.7",  0x080000, 0x5f227d7c, ROM_DATA | ROM_AT(0x1000000) | BRF_PRG | BRF_ESS }, //  8
    { "epr-18611b.8",  0x080000, 0x39a75fee, ROM_DATA | ROM_AT(0x1000000) | BRF_PRG | BRF_ESS }, //  9
    { "epr-18608b.5",  0x080000, 0x7df5082f, ROM_DATA | ROM_AT(0x1800000) | BRF_PRG | BRF_ESS }, // 10
    { "epr-18609b.6",  0x080000, 0xe771fec9, ROM_DATA | ROM_AT(0x1800000) | BRF_PRG | BRF_ESS }, // 11

    { "mpr-18622.29",  0x200000, 0xc74d99e3, ROM_COPRO | BRF_PRG | BRF_ESS                    }, // 12 Copro Data
    { "mpr-18623.30",  0x200000, 0x746ae931, ROM_COPRO | BRF_PRG | BRF_ESS                    }, // 13

    { "mpr-18616.17",  0x200000, 0x15a239be, ROM_POLY | BRF_GRA                               }, // 14 Polygons
    { "mpr-18619.21",  0x200000, 0x9d5e8e2b, ROM_POLY | BRF_GRA                               }, // 15
    { "mpr-18617.18",  0x200000, 0xa62cab7d, ROM_POLY | BRF_GRA                               }, // 16
    { "mpr-18620.22",  0x200000, 0x4d432afd, ROM_POLY | BRF_GRA                               }, // 17
    { "mpr-18618.19",  0x200000, 0xadab589f, ROM_POLY | BRF_GRA                               }, // 18
    { "mpr-18621.23",  0x200000, 0xf5eeaa95, ROM_POLY | BRF_GRA                               }, // 19

    { "mpr-18626.27",  0x200000, 0x9df0a961, ROM_TEX | BRF_GRA                                }, // 20 Textures
    { "mpr-18624.25",  0x200000, 0x1d74433e, ROM_TEX | BRF_GRA                                }, // 21
    { "mpr-18627.28",  0x200000, 0x946175a0, ROM_TEX | BRF_GRA                                }, // 22
    { "mpr-18625.26",  0x200000, 0x182fd572, ROM_TEX | BRF_GRA                                }, // 23

    { "epr-18628.31",  0x080000, 0xaa7dd79f, ROM_SCSP | BRF_PRG | BRF_ESS                     }, // 24 68K Code

    { "mpr-18629.32",  0x200000, 0x5d0006cc, ROM_SAMPLES | BRF_SND                            }, // 25 Samples
    { "mpr-18630.33",  0x200000, 0x9d405615, ROM_SAMPLES | BRF_SND                            }, // 26
    { "mpr-18631.34",  0x200000, 0x9dae5b45, ROM_SAMPLES | BRF_SND                            }, // 27
    { "mpr-18632.35",  0x200000, 0x39da6805, ROM_SAMPLES | BRF_SND                            }, // 28
};

STD_ROM_PICK(fvipersb)
STD_ROM_FN(fvipersb)

struct BurnDriver BurnDrvFvipersb = {
    "fvipersb", "fvipers", NULL, NULL, "1995",
    "Fighting Vipers (Revision B)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, fvipersbRomInfo, fvipersbRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    FvipersInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sonic Championship (USA)

static struct BurnRomInfo schampRomDesc[] = {
    { "epr-19141.15", 0x080000, 0xb942ef21, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19142.16", 0x080000, 0x2d54bd76, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-19007.11", 0x400000, 0x8b8ff751, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-19008.12", 0x400000, 0xa94654f5, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19005.9",  0x400000, 0x98cd1127, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-19006.10", 0x400000, 0xe79f0a26, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-19143.7",  0x080000, 0xf97176fd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-19144.8",  0x080000, 0xd040202a, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19015.29", 0x200000, 0xc74d99e3, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-19016.30", 0x200000, 0x746ae931, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19009.17", 0x400000, 0xfd410350, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-19012.21", 0x400000, 0x9bb7b5b6, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-19010.18", 0x400000, 0x6fd94187, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-19013.22", 0x400000, 0x9e232fe5, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-19019.27", 0x400000, 0x59121896, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-19017.25", 0x400000, 0x7b298379, ROM_TEX | BRF_GRA             }, // 15
    { "mpr-19020.28", 0x400000, 0x9540dba0, ROM_TEX | BRF_GRA             }, // 16
    { "mpr-19018.26", 0x400000, 0x3b7e7a12, ROM_TEX | BRF_GRA             }, // 17
    { "epr-19021.31", 0x080000, 0x0b9f7583, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 18 68K Code
    { "mpr-19022.32", 0x200000, 0x4381869b, ROM_SAMPLES | BRF_SND         }, // 19 Samples
    { "mpr-19023.33", 0x200000, 0x07c67f88, ROM_SAMPLES | BRF_SND         }, // 20
    { "mpr-19024.34", 0x200000, 0x15ff76d3, ROM_SAMPLES | BRF_SND         }, // 21
    { "mpr-19025.35", 0x200000, 0x6ad8fb70, ROM_SAMPLES | BRF_SND         }, // 22
};

STD_ROM_PICK(schamp)
STD_ROM_FN(schamp)

struct BurnDriver BurnDrvSchamp = {
    "schamp", NULL, NULL, NULL, "1996",
    "Sonic Championship (USA)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, FBF_SONIC,
    NULL, schampRomInfo, schampRomName, NULL, NULL, NULL, NULL, SchampInputInfo, Vf2DIPInfo,
    FvipersInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sonic the Fighters (Japan)

static struct BurnRomInfo sfightRomDesc[] = {
    { "epr-19001.15", 0x080000, 0x9b088511, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19002.16", 0x080000, 0x46f510da, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-19007.11", 0x400000, 0x8b8ff751, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-19008.12", 0x400000, 0xa94654f5, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19005.9",  0x400000, 0x98cd1127, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-19006.10", 0x400000, 0xe79f0a26, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-19003.7",  0x080000, 0x63bae5c5, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-19004.8",  0x080000, 0xc10c9f39, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19015.29", 0x200000, 0xc74d99e3, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-19016.30", 0x200000, 0x746ae931, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19009.17", 0x400000, 0xfd410350, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-19012.21", 0x400000, 0x9bb7b5b6, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-19010.18", 0x400000, 0x6fd94187, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-19013.22", 0x400000, 0x9e232fe5, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-19019.27", 0x400000, 0x59121896, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-19017.25", 0x400000, 0x7b298379, ROM_TEX | BRF_GRA             }, // 15
    { "mpr-19020.28", 0x400000, 0x9540dba0, ROM_TEX | BRF_GRA             }, // 16
    { "mpr-19018.26", 0x400000, 0x3b7e7a12, ROM_TEX | BRF_GRA             }, // 17
    { "epr-19021.31", 0x080000, 0x0b9f7583, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 18 68K Code
    { "mpr-19022.32", 0x200000, 0x4381869b, ROM_SAMPLES | BRF_SND         }, // 19 Samples
    { "mpr-19023.33", 0x200000, 0x07c67f88, ROM_SAMPLES | BRF_SND         }, // 20
    { "mpr-19024.34", 0x200000, 0x15ff76d3, ROM_SAMPLES | BRF_SND         }, // 21
    { "mpr-19025.35", 0x200000, 0x6ad8fb70, ROM_SAMPLES | BRF_SND         }, // 22
};

STD_ROM_PICK(sfight)
STD_ROM_FN(sfight)

struct BurnDriver BurnDrvSfight = {
    "sfight", "schamp", NULL, NULL, "1996",
    "Sonic the Fighters (Japan)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, FBF_SONIC,
    NULL, sfightRomInfo, sfightRomName, NULL, NULL, NULL, NULL, SchampInputInfo, Vf2DIPInfo,
    FvipersInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Striker (Revision A)

static struct BurnRomInfo vstrikerRomDesc[] = {
    { "epr-18068a.15", 0x020000, 0xafc69b54, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-18069a.16", 0x020000, 0x0243250c, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-18066a.13", 0x020000, 0xe658b33a, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-18067a.14", 0x020000, 0x49e94047, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-18055.11",  0x200000, 0x5aba9fc0, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-18056.12",  0x200000, 0x017f0c55, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-18053.9",   0x200000, 0x46c770c8, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-18054.10",  0x200000, 0x437af66e, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "epr-18070a.7",  0x080000, 0x1961e2fc, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "epr-18071a.8",  0x080000, 0xb2492dca, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18057.17",  0x200000, 0x890d8806, ROM_POLY | BRF_GRA           }, // 10 Polygons
    { "mpr-18059.21",  0x200000, 0xc5cdf534, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-18058.18",  0x200000, 0xd4cbdf7c, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-18060.22",  0x200000, 0x93d5c95f, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-18062.27",  0x200000, 0x126e7de3, ROM_TEX | BRF_GRA            }, // 14 Textures
    { "mpr-18061.25",  0x200000, 0xc37f1c67, ROM_TEX | BRF_GRA            }, // 15
    { "epr-18072.31",  0x020000, 0x73eabb58, ROM_SCSP | BRF_PRG | BRF_ESS }, // 16 68K Code
    { "mpr-18063.32",  0x200000, 0xb74d7c8a, ROM_SAMPLES | BRF_SND        }, // 17 Samples
    { "mpr-18064.33",  0x200000, 0x783b9910, ROM_SAMPLES | BRF_SND        }, // 18
    { "mpr-18065.34",  0x200000, 0x046b55fe, ROM_SAMPLES | BRF_SND        }, // 19
};

STD_ROM_PICK(vstriker)
STD_ROM_FN(vstriker)

static INT32 VstrikerInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    tex_size = 0x400000;
    return DrvInit();
}

struct BurnDriver BurnDrvVstriker = {
    "vstriker", NULL, NULL, NULL, "1994",
    "Virtua Striker (Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SPORTSFOOTBALL, 0,
    NULL, vstrikerRomInfo, vstrikerRomName, NULL, NULL, NULL, NULL, VstrikerInputInfo, Vf2DIPInfo,
    VstrikerInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Virtua Striker

static struct BurnRomInfo vstrikeroRomDesc[] = {
    { "epr-18068.15", 0x020000, 0x74a47795, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-18069.16", 0x020000, 0xf6c3fcbf, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-18066.13", 0x020000, 0xe774229e, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-18067.14", 0x020000, 0x7dfd950c, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-18055.11", 0x200000, 0x5aba9fc0, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-18056.12", 0x200000, 0x017f0c55, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-18053.9",  0x200000, 0x46c770c8, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-18054.10", 0x200000, 0x437af66e, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "epr-18070.7",  0x080000, 0xf52e4db5, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "epr-18071.8",  0x080000, 0x1be63a7d, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18057.17", 0x200000, 0x890d8806, ROM_POLY | BRF_GRA           }, // 10 Polygons
    { "mpr-18059.21", 0x200000, 0xc5cdf534, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-18058.18", 0x200000, 0xd4cbdf7c, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-18060.22", 0x200000, 0x93d5c95f, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-18062.27", 0x200000, 0x126e7de3, ROM_TEX | BRF_GRA            }, // 14 Textures
    { "mpr-18061.25", 0x200000, 0xc37f1c67, ROM_TEX | BRF_GRA            }, // 15
    { "epr-18072.31", 0x020000, 0x73eabb58, ROM_SCSP | BRF_PRG | BRF_ESS }, // 16 68K Code
    { "mpr-18063.32", 0x200000, 0xb74d7c8a, ROM_SAMPLES | BRF_SND        }, // 17 Samples
    { "mpr-18064.33", 0x200000, 0x783b9910, ROM_SAMPLES | BRF_SND        }, // 18
    { "mpr-18065.34", 0x200000, 0x046b55fe, ROM_SAMPLES | BRF_SND        }, // 19
};

STD_ROM_PICK(vstrikero)
STD_ROM_FN(vstrikero)

struct BurnDriver BurnDrvVstrikero = {
    "vstrikero", "vstriker", NULL, NULL, "1994",
    "Virtua Striker\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SPORTSFOOTBALL, 0,
    NULL, vstrikeroRomInfo, vstrikeroRomName, NULL, NULL, NULL, NULL, VstrikerInputInfo, Vf2DIPInfo,
    VstrikerInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Last Bronx (Export, Revision A)

static struct BurnRomInfo lastbrnxRomDesc[] = {
    { "epr-19061a.15", 0x080000, 0xc0aebab2, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19062a.16", 0x080000, 0xcdf597e8, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19050.11",  0x400000, 0xe6af2b61, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19051.12",  0x400000, 0x14b88961, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19048.9",   0x400000, 0x02180215, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19049.10",  0x400000, 0xdb7eecd6, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19052.17",  0x400000, 0xd7f27216, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-19053.21",  0x400000, 0x1f328465, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-19055.27",  0x200000, 0x85a57d49, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-19054.25",  0x200000, 0x05366277, ROM_TEX | BRF_GRA            }, //  9
    { "mpr-19056.31",  0x080000, 0x22a22918, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-19057.32",  0x400000, 0x64809438, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-19058.34",  0x400000, 0xe237c11c, ROM_SAMPLES | BRF_SND        }, // 12
};

STD_ROM_PICK(lastbrnx)
STD_ROM_FN(lastbrnx)

static INT32 LastbrnxInit()
{
    geo_mesh = 1;
    has_fb = 1;
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvLastbrnx = {
    "lastbrnx", NULL, NULL, NULL, "1996",
    "Last Bronx (Export, Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, lastbrnxRomInfo, lastbrnxRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    LastbrnxInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Last Bronx (USA, Revision A)

static struct BurnRomInfo lastbrnxuRomDesc[] = {
    { "epr-19059a.15", 0x080000, 0x25478257, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19060a.16", 0x080000, 0xc48906b2, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19050.11",  0x400000, 0xe6af2b61, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19051.12",  0x400000, 0x14b88961, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19048.9",   0x400000, 0x02180215, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19049.10",  0x400000, 0xdb7eecd6, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19052.17",  0x400000, 0xd7f27216, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-19053.21",  0x400000, 0x1f328465, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-19055.27",  0x200000, 0x85a57d49, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-19054.25",  0x200000, 0x05366277, ROM_TEX | BRF_GRA            }, //  9
    { "mpr-19056.31",  0x080000, 0x22a22918, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-19057.32",  0x400000, 0x64809438, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-19058.34",  0x400000, 0xe237c11c, ROM_SAMPLES | BRF_SND        }, // 12
};

STD_ROM_PICK(lastbrnxu)
STD_ROM_FN(lastbrnxu)

struct BurnDriver BurnDrvLastbrnxu = {
    "lastbrnxu", "lastbrnx", NULL, NULL, "1996",
    "Last Bronx (USA, Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, lastbrnxuRomInfo, lastbrnxuRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    LastbrnxInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Last Bronx: Tokyo Bangaichi (Japan, Revision A)

static struct BurnRomInfo lastbrnxjRomDesc[] = {
    { "epr-19046a.15", 0x080000, 0x75be7b7a, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19047a.16", 0x080000, 0x1f5541e2, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19050.11",  0x400000, 0xe6af2b61, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19051.12",  0x400000, 0x14b88961, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19048.9",   0x400000, 0x02180215, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19049.10",  0x400000, 0xdb7eecd6, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19052.17",  0x400000, 0xd7f27216, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-19053.21",  0x400000, 0x1f328465, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-19055.27",  0x200000, 0x85a57d49, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-19054.25",  0x200000, 0x05366277, ROM_TEX | BRF_GRA            }, //  9
    { "mpr-19056.31",  0x080000, 0x22a22918, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-19057.32",  0x400000, 0x64809438, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-19058.34",  0x400000, 0xe237c11c, ROM_SAMPLES | BRF_SND        }, // 12
};

STD_ROM_PICK(lastbrnxj)
STD_ROM_FN(lastbrnxj)

struct BurnDriver BurnDrvLastbrnxj = {
    "lastbrnxj", "lastbrnx", NULL, NULL, "1996",
    "Last Bronx: Tokyo Bangaichi (Japan, Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, lastbrnxjRomInfo, lastbrnxjRomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    LastbrnxInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Cyber Troopers Virtual-On - Twin (Export)

static struct BurnRomInfo vonRomDesc[] = {
    { "epr-18832.15", 0x080000, 0xb900c332, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18833.16", 0x080000, 0xc793c638, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-18666.13", 0x080000, 0x66edb432, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-18667.14", 0x080000, 0xb593d31f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18648.11", 0x400000, 0x2edbe489, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-18649.12", 0x400000, 0xe68c5aa6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-18650.9",  0x400000, 0x89a855b9, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-18651.10", 0x400000, 0xf4c23107, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-18662.29", 0x200000, 0xa33d3335, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-18663.30", 0x200000, 0xea74a641, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18654.17", 0x400000, 0x6a0caf29, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18655.21", 0x400000, 0xa4293e78, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18656.18", 0x400000, 0xb4f51e76, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18657.22", 0x400000, 0xa9be4674, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-18660.27", 0x200000, 0xe53663e5, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18658.25", 0x200000, 0x3d0fcd01, ROM_TEX | BRF_GRA             }, // 15
    { "mpr-18661.28", 0x200000, 0x52b50410, ROM_TEX | BRF_GRA             }, // 16
    { "mpr-18659.26", 0x200000, 0x27aa8ae2, ROM_TEX | BRF_GRA             }, // 17
    { "epr-18643a.7", 0x020000, 0xb5e048ec, BRF_OPT                       }, // 18 Unknown
    { "epr-18670.31", 0x080000, 0x3e715f76, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 19 68K Code
    { "mpr-18652.32", 0x400000, 0x037eee53, ROM_SAMPLES | BRF_SND         }, // 20 Samples
    { "mpr-18653.34", 0x400000, 0x9ec3e7bf, ROM_SAMPLES | BRF_SND         }, // 21
};

STD_ROM_PICK(von)
STD_ROM_FN(von)

static INT32 VonInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    tex_fill = 0xff;
    poly_fill = 0xff;
    return DrvInit();
}

struct BurnDriver BurnDrvVon = {
    "von", NULL, NULL, NULL, "1995",
    "Cyber Troopers Virtual-On - Twin (Export)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, vonRomInfo, vonRomName, NULL, NULL, NULL, NULL, VonInputInfo, VonDIPInfo,
    VonInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Cyber Troopers Virtual-On - Twin (USA, Revision B)

static struct BurnRomInfo vonuRomDesc[] = {
    { "epr-18828b.15", 0x080000, 0x6499cc59, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18829b.16", 0x080000, 0x0053b10f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-18666.13",  0x080000, 0x66edb432, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-18667.14",  0x080000, 0xb593d31f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18648.11",  0x400000, 0x2edbe489, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-18649.12",  0x400000, 0xe68c5aa6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-18650.9",   0x400000, 0x89a855b9, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-18651.10",  0x400000, 0xf4c23107, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-18662.29",  0x200000, 0xa33d3335, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-18663.30",  0x200000, 0xea74a641, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18654.17",  0x400000, 0x6a0caf29, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18655.21",  0x400000, 0xa4293e78, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18656.18",  0x400000, 0xb4f51e76, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18657.22",  0x400000, 0xa9be4674, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-18660.27",  0x200000, 0xe53663e5, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18658.25",  0x200000, 0x3d0fcd01, ROM_TEX | BRF_GRA             }, // 15
    { "mpr-18661.28",  0x200000, 0x52b50410, ROM_TEX | BRF_GRA             }, // 16
    { "mpr-18659.26",  0x200000, 0x27aa8ae2, ROM_TEX | BRF_GRA             }, // 17
    { "epr-18643a.7",  0x020000, 0xb5e048ec, BRF_OPT                       }, // 18 Unknown
    { "epr-18670.31",  0x080000, 0x3e715f76, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 19 68K Code
    { "mpr-18652.32",  0x400000, 0x037eee53, ROM_SAMPLES | BRF_SND         }, // 20 Samples
    { "mpr-18653.34",  0x400000, 0x9ec3e7bf, ROM_SAMPLES | BRF_SND         }, // 21
};

STD_ROM_PICK(vonu)
STD_ROM_FN(vonu)

struct BurnDriver BurnDrvVonu = {
    "vonu", "von", NULL, NULL, "1995",
    "Cyber Troopers Virtual-On - Twin (USA, Revision B)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, vonuRomInfo, vonuRomName, NULL, NULL, NULL, NULL, VonInputInfo, VonDIPInfo,
    VonInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Cyber Troopers Virtual-On - Twin (Japan, Revision B)

static struct BurnRomInfo vonjRomDesc[] = {
    { "epr-18664b.15", 0x080000, 0x27d0172c, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18665b.16", 0x080000, 0x2f0142ee, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-18666.13",  0x080000, 0x66edb432, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-18667.14",  0x080000, 0xb593d31f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18648.11",  0x400000, 0x2edbe489, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-18649.12",  0x400000, 0xe68c5aa6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-18650.9",   0x400000, 0x89a855b9, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-18651.10",  0x400000, 0xf4c23107, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-18662.29",  0x200000, 0xa33d3335, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-18663.30",  0x200000, 0xea74a641, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18654.17",  0x400000, 0x6a0caf29, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18655.21",  0x400000, 0xa4293e78, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18656.18",  0x400000, 0xb4f51e76, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18657.22",  0x400000, 0xa9be4674, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-18660.27",  0x200000, 0xe53663e5, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18658.25",  0x200000, 0x3d0fcd01, ROM_TEX | BRF_GRA             }, // 15
    { "mpr-18661.28",  0x200000, 0x52b50410, ROM_TEX | BRF_GRA             }, // 16
    { "mpr-18659.26",  0x200000, 0x27aa8ae2, ROM_TEX | BRF_GRA             }, // 17
    { "epr-18643a.7",  0x020000, 0xb5e048ec, BRF_OPT                       }, // 18 Unknown
    { "epr-18670.31",  0x080000, 0x3e715f76, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 19 68K Code
    { "mpr-18652.32",  0x400000, 0x037eee53, ROM_SAMPLES | BRF_SND         }, // 20 Samples
    { "mpr-18653.34",  0x400000, 0x9ec3e7bf, ROM_SAMPLES | BRF_SND         }, // 21
};

STD_ROM_PICK(vonj)
STD_ROM_FN(vonj)

struct BurnDriver BurnDrvVonj = {
    "vonj", "von", NULL, NULL, "1995",
    "Cyber Troopers Virtual-On - Twin (Japan, Revision B)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, vonjRomInfo, vonjRomName, NULL, NULL, NULL, NULL, VonInputInfo, VonDIPInfo,
    VonInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Cyber Troopers Virtual-On - Relay (Japan)

static struct BurnRomInfo vonrRomDesc[] = {
    { "epr-18671.15", 0x080000, 0xfdc01c6b, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18672.16", 0x080000, 0x98961f34, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-18666.13", 0x080000, 0x66edb432, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-18667.14", 0x080000, 0xb593d31f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18648.11", 0x400000, 0x2edbe489, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-18649.12", 0x400000, 0xe68c5aa6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-18650.9",  0x400000, 0x89a855b9, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-18651.10", 0x400000, 0xf4c23107, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-18662.29", 0x200000, 0xa33d3335, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-18663.30", 0x200000, 0xea74a641, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18654.17", 0x400000, 0x6a0caf29, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18655.21", 0x400000, 0xa4293e78, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18656.18", 0x400000, 0xb4f51e76, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18657.22", 0x400000, 0xa9be4674, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-18660.27", 0x200000, 0xe53663e5, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18658.25", 0x200000, 0x3d0fcd01, ROM_TEX | BRF_GRA             }, // 15
    { "mpr-18661.28", 0x200000, 0x52b50410, ROM_TEX | BRF_GRA             }, // 16
    { "mpr-18659.26", 0x200000, 0x27aa8ae2, ROM_TEX | BRF_GRA             }, // 17
    { "epr-18643a.7", 0x020000, 0xb5e048ec, BRF_OPT                       }, // 18 Unknown
    { "epr-18670.31", 0x080000, 0x3e715f76, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 19 68K Code
    { "mpr-18652.32", 0x400000, 0x037eee53, ROM_SAMPLES | BRF_SND         }, // 20 Samples
    { "mpr-18653.34", 0x400000, 0x9ec3e7bf, ROM_SAMPLES | BRF_SND         }, // 21
};

STD_ROM_PICK(vonr)
STD_ROM_FN(vonr)

struct BurnDriverD BurnDrvVonr = {
    "vonr", "von", NULL, NULL, "1995",
    "Cyber Troopers Virtual-On - Relay (Japan)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_NOT_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, vonrRomInfo, vonrRomName, NULL, NULL, NULL, NULL, VonInputInfo, VonDIPInfo,
    VonInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dynamite Baseball

static struct BurnRomInfo dynabbRomDesc[] = {
    { "epr-19170.15", 0x080000, 0xe00eb49e, ROM_I960 | BRF_PRG | BRF_ESS                    }, //  0 i960 Code
    { "epr-19171.16", 0x080000, 0x9878d67d, ROM_I960 | BRF_PRG | BRF_ESS                    }, //  1
    { "epr-19168.13", 0x080000, 0x041da66b, ROM_I960 | BRF_PRG | BRF_ESS                    }, //  2
    { "epr-19169.14", 0x080000, 0x91a5acef, ROM_I960 | BRF_PRG | BRF_ESS                    }, //  3
    { "mpr-19176.9",  0x400000, 0x2c4e90f5, ROM_DATA | ROM_AT(0x800000) | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-19177.10", 0x400000, 0xb0f1e512, ROM_DATA | ROM_AT(0x800000) | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19174.7",  0x400000, 0x057e5200, ROM_DATA | BRF_PRG | BRF_ESS                    }, //  6
    { "mpr-19175.8",  0x400000, 0x85254156, ROM_DATA | BRF_PRG | BRF_ESS                    }, //  7
    { "mpr-19172.5",  0x400000, 0x9214aaaf, ROM_DATA | BRF_PRG | BRF_ESS                    }, //  8
    { "mpr-19173.6",  0x400000, 0x31adbeed, ROM_DATA | BRF_PRG | BRF_ESS                    }, //  9
    { "mpr-19178.17", 0x400000, 0x0d621e21, ROM_POLY | BRF_GRA                              }, // 10 Polygons
    { "mpr-19180.21", 0x400000, 0xd2e311a5, ROM_POLY | BRF_GRA                              }, // 11
    { "mpr-19179.18", 0x400000, 0x337a4ec2, ROM_POLY | BRF_GRA                              }, // 12
    { "mpr-19181.22", 0x400000, 0x09a86c33, ROM_POLY | BRF_GRA                              }, // 13
    { "mpr-19183.27", 0x400000, 0x5e29074b, ROM_TEX | BRF_GRA                               }, // 14 Textures
    { "mpr-19182.25", 0x400000, 0xc899923d, ROM_TEX | BRF_GRA                               }, // 15
    { "epr-19184.31", 0x080000, 0xc013a163, ROM_SCSP | BRF_PRG | BRF_ESS                    }, // 16 68K Code
    { "mpr-19185.32", 0x200000, 0x5175b7d8, ROM_SAMPLES | BRF_SND                           }, // 17 Samples
    { "mpr-19186.33", 0x200000, 0xf23440b5, ROM_SAMPLES | BRF_SND                           }, // 18
    { "mpr-19187.34", 0x200000, 0x20918769, ROM_SAMPLES | BRF_SND                           }, // 19
};

STD_ROM_PICK(dynabb)
STD_ROM_FN(dynabb)

static INT32 DynabbInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    analog_layout = AN_DYNABB;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvDynabb = {
    "dynabb", NULL, NULL, NULL, "1996",
    "Dynamite Baseball\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, dynabbRomInfo, dynabbRomName, NULL, NULL, NULL, NULL, DynabbInputInfo, Vf2DIPInfo,
    DynabbInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// INDY 500 Twin (Revision A, Newer)

static struct BurnRomInfo indy500RomDesc[] = {
    { "epr-18598a.15", 0x080000, 0x3cdcac0f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18599a.16", 0x080000, 0x32bde9a2, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-18237.11",  0x400000, 0x37e4255a, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-18238.12",  0x400000, 0xbf837bac, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18239.9",   0x400000, 0x9a2db86e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-18240.10",  0x400000, 0xab46a35f, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-18596.7",   0x080000, 0x8be1a5cd, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-18597.8",   0x080000, 0x44824e38, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-18249.29",  0x080000, 0xa399f023, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "epr-18250.30",  0x080000, 0x7479ad52, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18233.17",  0x400000, 0x48a024d3, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18234.21",  0x400000, 0x1178bfc8, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18235.18",  0x400000, 0xe7d70d59, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18236.22",  0x400000, 0x6ca29e0e, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-18232.27",  0x400000, 0xf962347d, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18231.25",  0x400000, 0x673d5338, ROM_TEX | BRF_GRA             }, // 15
    { "epr-18600.31",  0x040000, 0x269ee4a0, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 16 68K Code
    { "mpr-18241.32",  0x200000, 0x3a380ae1, ROM_SAMPLES | BRF_SND         }, // 17 Samples
    { "mpr-18242.33",  0x200000, 0x1cc3deae, ROM_SAMPLES | BRF_SND         }, // 18
    { "mpr-18243.34",  0x200000, 0xa00a0053, ROM_SAMPLES | BRF_SND         }, // 19
    { "mpr-18244.35",  0x200000, 0xbfa75beb, ROM_SAMPLES | BRF_SND         }, // 20
};

STD_ROM_PICK(indy500)
STD_ROM_FN(indy500)

static INT32 Indy500Init()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    analog_layout = AN_INDY500;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvIndy500 = {
    "indy500", NULL, NULL, NULL, "1995",
    "INDY 500 Twin (Revision A, Newer)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, indy500RomInfo, indy500RomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    Indy500Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// INDY 500 Deluxe (Revision A)

static struct BurnRomInfo indy500dRomDesc[] = {
    { "epr-18251a.15", 0x080000, 0xfdabb40b, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18252a.16", 0x080000, 0x4935832a, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-18237.11",  0x400000, 0x37e4255a, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-18238.12",  0x400000, 0xbf837bac, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18239.9",   0x400000, 0x9a2db86e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-18240.10",  0x400000, 0xab46a35f, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-18245.7",   0x080000, 0x854b1037, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-18246.8",   0x080000, 0x1a68acdc, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-18249.29",  0x080000, 0xa399f023, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "epr-18250.30",  0x080000, 0x7479ad52, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18233.17",  0x400000, 0x48a024d3, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18234.21",  0x400000, 0x1178bfc8, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18235.18",  0x400000, 0xe7d70d59, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18236.22",  0x400000, 0x6ca29e0e, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-18232.27",  0x400000, 0xf962347d, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18231.25",  0x400000, 0x673d5338, ROM_TEX | BRF_GRA             }, // 15
    { "epr-18253.31",  0x040000, 0x2934e034, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 16 68K Code
    { "mpr-18241.32",  0x200000, 0x3a380ae1, ROM_SAMPLES | BRF_SND         }, // 17 Samples
    { "mpr-18242.33",  0x200000, 0x1cc3deae, ROM_SAMPLES | BRF_SND         }, // 18
    { "mpr-18243.34",  0x200000, 0xa00a0053, ROM_SAMPLES | BRF_SND         }, // 19
    { "mpr-18244.35",  0x200000, 0xbfa75beb, ROM_SAMPLES | BRF_SND         }, // 20
};

STD_ROM_PICK(indy500d)
STD_ROM_FN(indy500d)

struct BurnDriver BurnDrvIndy500d = {
    "indy500d", "indy500", NULL, NULL, "1995",
    "INDY 500 Deluxe (Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, indy500dRomInfo, indy500dRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    Indy500Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// INDY 500 Twin (Revision A)

static struct BurnRomInfo indy500toRomDesc[] = {
    { "epr-18254a.15", 0x080000, 0xad0f1fc5, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18255a.16", 0x080000, 0x784daab8, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-18237.11",  0x400000, 0x37e4255a, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-18238.12",  0x400000, 0xbf837bac, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18239.9",   0x400000, 0x9a2db86e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-18240.10",  0x400000, 0xab46a35f, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-18389.7",   0x080000, 0xd22ea019, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-18390.8",   0x080000, 0x38e796e5, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-18249.29",  0x080000, 0xa399f023, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "epr-18250.30",  0x080000, 0x7479ad52, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18233.17",  0x400000, 0x48a024d3, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-18234.21",  0x400000, 0x1178bfc8, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18235.18",  0x400000, 0xe7d70d59, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-18236.22",  0x400000, 0x6ca29e0e, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-18232.27",  0x400000, 0xf962347d, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-18231.25",  0x400000, 0x673d5338, ROM_TEX | BRF_GRA             }, // 15
    { "epr-18391.31",  0x040000, 0x79579b72, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 16 68K Code
    { "mpr-18241.32",  0x200000, 0x3a380ae1, ROM_SAMPLES | BRF_SND         }, // 17 Samples
    { "mpr-18242.33",  0x200000, 0x1cc3deae, ROM_SAMPLES | BRF_SND         }, // 18
    { "mpr-18243.34",  0x200000, 0xa00a0053, ROM_SAMPLES | BRF_SND         }, // 19
    { "mpr-18244.35",  0x200000, 0xbfa75beb, ROM_SAMPLES | BRF_SND         }, // 20
};

STD_ROM_PICK(indy500to)
STD_ROM_FN(indy500to)

struct BurnDriver BurnDrvIndy500to = {
    "indy500to", "indy500", NULL, NULL, "1995",
    "INDY 500 Twin (Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, indy500toRomInfo, indy500toRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    Indy500Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Super GT 24h

static struct BurnRomInfo sgt24hRomDesc[] = {
    { "epr-19155.15", 0x080000, 0x593952fd, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19156.16", 0x080000, 0xa91fc4ee, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-19146.11", 0x400000, 0xd66b5b0f, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-19147.12", 0x400000, 0xd5558f48, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19148.9",  0x400000, 0xa14c86db, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-19149.10", 0x400000, 0x94ef5849, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-19150.17", 0x400000, 0xe0ad870e, ROM_POLY | BRF_GRA            }, //  6 Polygons
    { "mpr-19151.21", 0x400000, 0xe2a1b125, ROM_POLY | BRF_GRA            }, //  7
    { "mpr-19153.27", 0x200000, 0x136adfd0, ROM_TEX | BRF_GRA             }, //  8 Textures
    { "mpr-19152.25", 0x200000, 0x363769a2, ROM_TEX | BRF_GRA             }, //  9
    { "epr-18643a.7", 0x020000, 0xb5e048ec, ROM_DRIVE | BRF_PRG | BRF_OPT }, // 10 Drive Board
    { "epr-19157.31", 0x080000, 0x8ffea0cf, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 11 68K Code
    { "mpr-19154.32", 0x400000, 0x7cd9e679, ROM_SAMPLES | BRF_SND         }, // 12 Samples
};

STD_ROM_PICK(sgt24h)
STD_ROM_FN(sgt24h)

static INT32 Sgt24hInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    analog_layout = AN_SGT24H;
    tex_size = 0x400000;
    return DrvInit();
}

struct BurnDriver BurnDrvSgt24h = {
    "sgt24h", NULL, NULL, NULL, "1996",
    "Super GT 24h\0", NULL, "Jaleco", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, sgt24hRomInfo, sgt24hRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    Sgt24hInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Gunblade NY (Revision A)

static struct BurnRomInfo gunbladeRomDesc[] = {
    { "epr-18988a.15", 0x080000, 0xf63f1ad2, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-18989a.16", 0x080000, 0xc1c84d65, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-18974.11",  0x400000, 0xe29ecaff, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-18975.12",  0x400000, 0xd8187582, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-18976.9",   0x400000, 0xc95c15eb, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-18977.10",  0x400000, 0xdb8f5b6f, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-18986.29",  0x400000, 0x04820f7b, ROM_COPRO | BRF_PRG | BRF_ESS }, //  6 Copro Data
    { "mpr-18987.30",  0x400000, 0x2419367f, ROM_COPRO | BRF_PRG | BRF_ESS }, //  7
    { "mpr-18980.17",  0x400000, 0x22345534, ROM_POLY | BRF_GRA            }, //  8 Polygons
    { "mpr-18981.21",  0x400000, 0x2544a33d, ROM_POLY | BRF_GRA            }, //  9
    { "mpr-18982.18",  0x400000, 0xd0a92b2a, ROM_POLY | BRF_GRA            }, // 10
    { "mpr-18983.22",  0x400000, 0x1b4af982, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-18985.27",  0x400000, 0xad6166e3, ROM_TEX | BRF_GRA             }, // 12 Textures
    { "mpr-18984.25",  0x400000, 0x756f6f37, ROM_TEX | BRF_GRA             }, // 13
    { "epr-18990.31",  0x080000, 0x02b1b0d1, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 14 68K Code
    { "mpr-18978.32",  0x400000, 0x0f78b3e3, ROM_SAMPLES | BRF_SND         }, // 15 Samples
    { "mpr-18979.34",  0x400000, 0xf13ea36f, ROM_SAMPLES | BRF_SND         }, // 16
};

STD_ROM_PICK(gunblade)
STD_ROM_FN(gunblade)

static INT32 GunbladeInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    gun_game = 3;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvGunblade = {
    "gunblade", NULL, NULL, NULL, "1995",
    "Gunblade NY (Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, gunbladeRomInfo, gunbladeRomName, NULL, NULL, NULL, NULL, GunAnalogInputInfo, Indy500DIPInfo,
    GunbladeInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Rail Chase 2 (Revision A)

static struct BurnRomInfo rchase2RomDesc[] = {
    { "epr-18045a.15", 0x080000, 0xbfca0314, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-18046a.16", 0x080000, 0x0b8d3074, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-18074a.13", 0x080000, 0xca4b58df, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-18075a.14", 0x080000, 0xb82672e4, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-18037.11",  0x200000, 0xdea8f896, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-18038.12",  0x200000, 0x441f7709, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-18039.9",   0x200000, 0xb98c6f06, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-18040.10",  0x200000, 0x0d872667, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-18041.7",   0x200000, 0xe511ab0a, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-18042.8",   0x200000, 0xe9a04159, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18043.5",   0x200000, 0xff84dfd6, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-18044.6",   0x200000, 0xab9b406d, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-18031.17",  0x200000, 0x25d0deae, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-18032.21",  0x200000, 0xdbae35c2, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-18033.18",  0x200000, 0x1e75946c, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-18034.22",  0x200000, 0x215235ad, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-18035.27",  0x200000, 0x4423f66e, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-18036.25",  0x200000, 0x69221cf5, ROM_TEX | BRF_GRA            }, // 17
    { "epr-18047.31",  0x080000, 0x4c31d459, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-18029.32",  0x200000, 0xf6804150, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-18030.33",  0x200000, 0x1167615d, ROM_SAMPLES | BRF_SND        }, // 20
    { "epr-17895.ic8", 0x008000, 0x8fd7003d, BRF_OPT                      }, // 21 I/O CPU
};

STD_ROM_PICK(rchase2)
STD_ROM_FN(rchase2)

static INT32 Rchase2Init()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    gun_game = 4;
    rchase2_seat = 1;
    samples_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvRchase2 = {
    "rchase2", NULL, NULL, NULL, "1994",
    "Rail Chase 2 (Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, rchase2RomInfo, rchase2RomName, NULL, NULL, NULL, NULL, GunAnalogInputInfo, Indy500DIPInfo,
    Rchase2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Rail Chase 2

static struct BurnRomInfo rchase2aRomDesc[] = {
    { "epr-18143.15",  0x080000, 0x07ae7e58, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-18144.16",  0x080000, 0xa1aa3e54, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-18145.13",  0x080000, 0x8d685f38, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-18146.14",  0x080000, 0x412df17a, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-18037.11",  0x200000, 0xdea8f896, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-18038.12",  0x200000, 0x441f7709, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-18039.9",   0x200000, 0xb98c6f06, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-18040.10",  0x200000, 0x0d872667, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-18041.7",   0x200000, 0xe511ab0a, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-18042.8",   0x200000, 0xe9a04159, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-18043.5",   0x200000, 0xff84dfd6, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-18044.6",   0x200000, 0xab9b406d, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-18031.17",  0x200000, 0x25d0deae, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-18032.21",  0x200000, 0xdbae35c2, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-18033.18",  0x200000, 0x1e75946c, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-18034.22",  0x200000, 0x215235ad, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-18035.27",  0x200000, 0x4423f66e, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-18036.25",  0x200000, 0x69221cf5, ROM_TEX | BRF_GRA            }, // 17
    { "epr-18047.31",  0x080000, 0x4c31d459, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-18029.32",  0x200000, 0xf6804150, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-18030.33",  0x200000, 0x1167615d, ROM_SAMPLES | BRF_SND        }, // 20
    { "epr-17895.ic8", 0x008000, 0x8fd7003d, BRF_OPT                      }, // 21 I/O CPU
};

STD_ROM_PICK(rchase2a)
STD_ROM_FN(rchase2a)

static INT32 Rchase2aInit()
{
    gun_pots_full = 1;
    return Rchase2Init();
}

struct BurnDriver BurnDrvRchase2a = {
    "rchase2a", "rchase2", NULL, NULL, "1994",
    "Rail Chase 2\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, rchase2aRomInfo, rchase2aRomName, NULL, NULL, NULL, NULL, GunAnalogInputInfo, Indy500DIPInfo,
    Rchase2aInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dead or Alive (Model 2B, Revision C)

static struct BurnRomInfo doaRomDesc[] = {
    { "epr-19379c.15", 0x080000, 0x5cc62fbe, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19380c.16", 0x080000, 0x58cfeaa9, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19318.11",  0x400000, 0xab431bfe, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19319.12",  0x400000, 0xc5cb694d, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19316.9",   0x400000, 0x2d2d1b1a, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19317.10",  0x400000, 0x96b17bcf, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19314.7",   0x400000, 0xa8d963fb, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-19315.8",   0x400000, 0x90ae5682, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-19312.5",   0x200000, 0x1dcedb10, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-19313.6",   0x200000, 0x8c63055e, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19322.17",  0x400000, 0xd0e6ecf0, ROM_POLY | BRF_GRA           }, // 10 Polygons
    { "mpr-19325.21",  0x400000, 0x7cbe432d, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-19323.18",  0x400000, 0x453d3f4a, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-19326.22",  0x400000, 0xb976da02, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-19324.19",  0x400000, 0x0d6bf454, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-19327.23",  0x400000, 0x6a75634c, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-19321.27",  0x400000, 0x9c49e845, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-19320.25",  0x400000, 0x190c017f, ROM_TEX | BRF_GRA            }, // 17
    { "epr-19328.31",  0x080000, 0x400bdbfb, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-19329.32",  0x200000, 0x8fd2708a, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-19330.33",  0x200000, 0x0c69787d, ROM_SAMPLES | BRF_SND        }, // 20
    { "mpr-19331.34",  0x200000, 0xc18ea0b8, ROM_SAMPLES | BRF_SND        }, // 21
    { "mpr-19332.35",  0x200000, 0x2877f96f, ROM_SAMPLES | BRF_SND        }, // 22
};

STD_ROM_PICK(doa)
STD_ROM_FN(doa)

static INT32 DoaInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    prot_0229 = 1;
    poly_fill = 0xff;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvDoa = {
    "doa", NULL, NULL, NULL, "1996",
    "Dead or Alive (Model 2B, Revision C)\0", NULL, "Tecmo", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, doaRomInfo, doaRomName, NULL, NULL, NULL, NULL, DoaInputInfo, Vf2DIPInfo,
    DoaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dead or Alive (Model 2A, Revision A)

static struct BurnRomInfo doaaRomDesc[] = {
    { "epr-19310a.12", 0x080000, 0x06486f7a, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19311a.13", 0x080000, 0x1be62912, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19318.10",  0x400000, 0xab431bfe, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19319.11",  0x400000, 0xc5cb694d, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19316.8",   0x400000, 0x2d2d1b1a, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19317.9",   0x400000, 0x96b17bcf, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19314.6",   0x400000, 0xa8d963fb, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-19315.7",   0x400000, 0x90ae5682, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-19312.4",   0x200000, 0x1dcedb10, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-19313.5",   0x200000, 0x8c63055e, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19322.16",  0x400000, 0xd0e6ecf0, ROM_POLY | BRF_GRA           }, // 10 Polygons
    { "mpr-19325.20",  0x400000, 0x7cbe432d, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-19323.17",  0x400000, 0x453d3f4a, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-19326.21",  0x400000, 0xb976da02, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-19324.18",  0x400000, 0x0d6bf454, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-19327.22",  0x400000, 0x6a75634c, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-19321.25",  0x400000, 0x9c49e845, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-19320.24",  0x400000, 0x190c017f, ROM_TEX | BRF_GRA            }, // 17
    { "epr-19328.30",  0x080000, 0x400bdbfb, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-19329.31",  0x200000, 0x8fd2708a, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-19330.32",  0x200000, 0x0c69787d, ROM_SAMPLES | BRF_SND        }, // 20
    { "mpr-19331.36",  0x200000, 0xc18ea0b8, ROM_SAMPLES | BRF_SND        }, // 21
    { "mpr-19332.37",  0x200000, 0x2877f96f, ROM_SAMPLES | BRF_SND        }, // 22
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 23 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 24
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 25 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 26
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 27 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 28
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 29 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 30
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 31
};

STD_ROM_PICK(doaa)
STD_ROM_FN(doaa)

static INT32 DoaaInit()
{
    board_2a = 1;
    data_mirror = 2;
    prot_0229 = 1;
    poly_fill = 0xff;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvDoaa = {
    "doaa", "doa", NULL, NULL, "1996",
    "Dead or Alive (Model 2A, Revision A)\0", NULL, "Tecmo", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, doaaRomInfo, doaaRomName, NULL, NULL, NULL, NULL, DoaInputInfo, Vf2DIPInfo,
    DoaaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dead or Alive (Model 2A)

static struct BurnRomInfo doaabRomDesc[] = {
    { "epr-19310.12",  0x080000, 0x3c571e75, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19311.13",  0x080000, 0x8818363d, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19318.10",  0x400000, 0xab431bfe, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19319.11",  0x400000, 0xc5cb694d, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19316.8",   0x400000, 0x2d2d1b1a, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19317.9",   0x400000, 0x96b17bcf, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19314.6",   0x400000, 0xa8d963fb, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-19315.7",   0x400000, 0x90ae5682, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-19312.4",   0x200000, 0x1dcedb10, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-19313.5",   0x200000, 0x8c63055e, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19322.16",  0x400000, 0xd0e6ecf0, ROM_POLY | BRF_GRA           }, // 10 Polygons
    { "mpr-19325.20",  0x400000, 0x7cbe432d, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-19323.17",  0x400000, 0x453d3f4a, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-19326.21",  0x400000, 0xb976da02, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-19324.18",  0x400000, 0x0d6bf454, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-19327.22",  0x400000, 0x6a75634c, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-19321.25",  0x400000, 0x9c49e845, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-19320.24",  0x400000, 0x190c017f, ROM_TEX | BRF_GRA            }, // 17
    { "epr-19328.30",  0x080000, 0x400bdbfb, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-19329.31",  0x200000, 0x8fd2708a, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-19330.32",  0x200000, 0x0c69787d, ROM_SAMPLES | BRF_SND        }, // 20
    { "mpr-19331.36",  0x200000, 0xc18ea0b8, ROM_SAMPLES | BRF_SND        }, // 21
    { "mpr-19332.37",  0x200000, 0x2877f96f, ROM_SAMPLES | BRF_SND        }, // 22
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 23 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 24
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 25 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 26
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 27 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 28
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 29 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 30
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 31
};

STD_ROM_PICK(doaab)
STD_ROM_FN(doaab)

struct BurnDriver BurnDrvDoaab = {
    "doaab", "doa", NULL, NULL, "1996",
    "Dead or Alive (Model 2A)\0", NULL, "Tecmo", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, doaabRomInfo, doaabRomName, NULL, NULL, NULL, NULL, DoaInputInfo, Vf2DIPInfo,
    DoaaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dead or Alive (Export, Model 2A, Revision A)

static struct BurnRomInfo doaaeRomDesc[] = {
    { "epr-19383a.12", 0x080000, 0x42e61481, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19384a.13", 0x080000, 0x034a3ab9, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19318.10",  0x400000, 0xab431bfe, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19319.11",  0x400000, 0xc5cb694d, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19316.8",   0x400000, 0x2d2d1b1a, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19317.9",   0x400000, 0x96b17bcf, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19314.6",   0x400000, 0xa8d963fb, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-19315.7",   0x400000, 0x90ae5682, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-19312.4",   0x200000, 0x1dcedb10, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-19313.5",   0x200000, 0x8c63055e, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19322.16",  0x400000, 0xd0e6ecf0, ROM_POLY | BRF_GRA           }, // 10 Polygons
    { "mpr-19325.20",  0x400000, 0x7cbe432d, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-19323.17",  0x400000, 0x453d3f4a, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-19326.21",  0x400000, 0xb976da02, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-19324.18",  0x400000, 0x0d6bf454, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-19327.22",  0x400000, 0x6a75634c, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-19321.25",  0x400000, 0x9c49e845, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-19320.24",  0x400000, 0x190c017f, ROM_TEX | BRF_GRA            }, // 17
    { "epr-19328.30",  0x080000, 0x400bdbfb, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-19329.31",  0x200000, 0x8fd2708a, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-19330.32",  0x200000, 0x0c69787d, ROM_SAMPLES | BRF_SND        }, // 20
    { "mpr-19331.36",  0x200000, 0xc18ea0b8, ROM_SAMPLES | BRF_SND        }, // 21
    { "mpr-19332.37",  0x200000, 0x2877f96f, ROM_SAMPLES | BRF_SND        }, // 22
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 23 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 24
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 25 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 26
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 27 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 28
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 29 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 30
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 31
};

STD_ROM_PICK(doaae)
STD_ROM_FN(doaae)

struct BurnDriver BurnDrvDoaae = {
    "doaae", "doa", NULL, NULL, "1996",
    "Dead or Alive (Export, Model 2A, Revision A)\0", NULL, "Tecmo", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, doaaeRomInfo, doaaeRomName, NULL, NULL, NULL, NULL, DoaInputInfo, Vf2DIPInfo,
    DoaaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dead or Alive (Model 2B, Revision B)

static struct BurnRomInfo doabRomDesc[] = {
    { "epr-19379b.15", 0x080000, 0x8a10a944, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19380b.16", 0x080000, 0x766c1ec8, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19318.11",  0x400000, 0xab431bfe, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19319.12",  0x400000, 0xc5cb694d, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19316.9",   0x400000, 0x2d2d1b1a, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19317.10",  0x400000, 0x96b17bcf, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19314.7",   0x400000, 0xa8d963fb, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-19315.8",   0x400000, 0x90ae5682, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-19312.5",   0x200000, 0x1dcedb10, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-19313.6",   0x200000, 0x8c63055e, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19322.17",  0x400000, 0xd0e6ecf0, ROM_POLY | BRF_GRA           }, // 10 Polygons
    { "mpr-19325.21",  0x400000, 0x7cbe432d, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-19323.18",  0x400000, 0x453d3f4a, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-19326.22",  0x400000, 0xb976da02, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-19324.19",  0x400000, 0x0d6bf454, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-19327.23",  0x400000, 0x6a75634c, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-19321.27",  0x400000, 0x9c49e845, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-19320.25",  0x400000, 0x190c017f, ROM_TEX | BRF_GRA            }, // 17
    { "epr-19328.31",  0x080000, 0x400bdbfb, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-19329.32",  0x200000, 0x8fd2708a, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-19330.33",  0x200000, 0x0c69787d, ROM_SAMPLES | BRF_SND        }, // 20
    { "mpr-19331.34",  0x200000, 0xc18ea0b8, ROM_SAMPLES | BRF_SND        }, // 21
    { "mpr-19332.35",  0x200000, 0x2877f96f, ROM_SAMPLES | BRF_SND        }, // 22
};

STD_ROM_PICK(doab)
STD_ROM_FN(doab)

struct BurnDriver BurnDrvDoab = {
    "doab", "doa", NULL, NULL, "1996",
    "Dead or Alive (Model 2B, Revision B)\0", NULL, "Tecmo", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VSFIGHT, 0,
    NULL, doabRomInfo, doabRomName, NULL, NULL, NULL, NULL, DoaInputInfo, Vf2DIPInfo,
    DoaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Zero Gunner (Export, Model 2B)

static struct BurnRomInfo zerogunRomDesc[] = {
    { "epr-20439.15", 0x080000, 0x10125381, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20440.16", 0x080000, 0xce872747, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-20296.11", 0x400000, 0x072d8a5e, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-20297.12", 0x400000, 0xba6a825b, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20294.9",  0x400000, 0xa0bd1474, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-20295.10", 0x400000, 0xc548cced, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20298.17", 0x400000, 0x8ab782fc, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-20299.21", 0x400000, 0x90e20cdb, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-20301.27", 0x200000, 0x52010fb2, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-20300.25", 0x200000, 0x6f042792, ROM_TEX | BRF_GRA            }, //  9
    { "epr-20302.31", 0x080000, 0x44ff50d2, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-20303.32", 0x200000, 0xc040973f, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-20304.33", 0x200000, 0x6decfe83, ROM_SAMPLES | BRF_SND        }, // 12
};

STD_ROM_PICK(zerogun)
STD_ROM_FN(zerogun)

static INT32 ZerogunInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    tex_size = 0x400000;
    prot_5881 = 0x042c0d13; // the key
    return DrvInit();
}

struct BurnDriver BurnDrvZerogun = {
    "zerogun", NULL, NULL, NULL, "1997",
    "Zero Gunner (Export, Model 2B)\0", NULL, "Psikyo", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_VERSHOOT, 0,
    NULL, zerogunRomInfo, zerogunRomName, NULL, NULL, NULL, NULL, ZerogunInputInfo, ZerogunDIPInfo,
    ZerogunInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Zero Gunner (Export, Model 2A)

static struct BurnRomInfo zerogunaRomDesc[] = {
    { "epr-20437.12",  0x080000, 0xfad30cc0, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20438.13",  0x080000, 0xca364408, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-20296.10",  0x400000, 0x072d8a5e, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-20297.11",  0x400000, 0xba6a825b, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20294.8",   0x400000, 0xa0bd1474, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-20295.9",   0x400000, 0xc548cced, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20298.16",  0x400000, 0x8ab782fc, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-20299.20",  0x400000, 0x90e20cdb, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-20301.25",  0x200000, 0x52010fb2, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-20300.24",  0x200000, 0x6f042792, ROM_TEX | BRF_GRA            }, //  9
    { "epr-20302.30",  0x080000, 0x44ff50d2, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-20303.31",  0x200000, 0xc040973f, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-20304.32",  0x200000, 0x6decfe83, ROM_SAMPLES | BRF_SND        }, // 12
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 13 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 14
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 15 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 16
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 17 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 18
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 19 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 20
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 21
};

STD_ROM_PICK(zeroguna)
STD_ROM_FN(zeroguna)

static INT32 ZerogunaInit()
{
    board_2a = 1;
    data_mirror = 2;
    tex_size = 0x400000;
    prot_5881 = 0x042c0d13;
    return DrvInit();
}

struct BurnDriver BurnDrvZeroguna = {
    "zeroguna", "zerogun", NULL, NULL, "1997",
    "Zero Gunner (Export, Model 2A)\0", NULL, "Psikyo", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VERSHOOT, 0,
    NULL, zerogunaRomInfo, zerogunaRomName, NULL, NULL, NULL, NULL, ZerogunInputInfo, ZerogunDIPInfo,
    ZerogunaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Zero Gunner (Japan, Model 2A)

static struct BurnRomInfo zerogunajRomDesc[] = {
    { "epr-20288.12",  0x080000, 0x162305d5, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20289.13",  0x080000, 0xb5acb940, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-20296.10",  0x400000, 0x072d8a5e, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-20297.11",  0x400000, 0xba6a825b, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20294.8",   0x400000, 0xa0bd1474, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-20295.9",   0x400000, 0xc548cced, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20298.16",  0x400000, 0x8ab782fc, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-20299.20",  0x400000, 0x90e20cdb, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-20301.25",  0x200000, 0x52010fb2, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-20300.24",  0x200000, 0x6f042792, ROM_TEX | BRF_GRA            }, //  9
    { "epr-20302.30",  0x080000, 0x44ff50d2, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-20303.31",  0x200000, 0xc040973f, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-20304.32",  0x200000, 0x6decfe83, ROM_SAMPLES | BRF_SND        }, // 12
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 13 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 14
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 15 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 16
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 17 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 18
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 19 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 20
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 21
};

STD_ROM_PICK(zerogunaj)
STD_ROM_FN(zerogunaj)

struct BurnDriver BurnDrvZerogunaj = {
    "zerogunaj", "zerogun", NULL, NULL, "1997",
    "Zero Gunner (Japan, Model 2A)\0", NULL, "Psikyo", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VERSHOOT, 0,
    NULL, zerogunajRomInfo, zerogunajRomName, NULL, NULL, NULL, NULL, ZerogunInputInfo, ZerogunDIPInfo,
    ZerogunaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Zero Gunner (Japan, Model 2B)

static struct BurnRomInfo zerogunjRomDesc[] = {
    { "epr-20290.15", 0x080000, 0x9ce3ad21, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20291.16", 0x080000, 0x7267a03d, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-20296.11", 0x400000, 0x072d8a5e, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-20297.12", 0x400000, 0xba6a825b, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20294.9",  0x400000, 0xa0bd1474, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-20295.10", 0x400000, 0xc548cced, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20298.17", 0x400000, 0x8ab782fc, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-20299.21", 0x400000, 0x90e20cdb, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-20301.27", 0x200000, 0x52010fb2, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-20300.25", 0x200000, 0x6f042792, ROM_TEX | BRF_GRA            }, //  9
    { "epr-20302.31", 0x080000, 0x44ff50d2, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-20303.32", 0x200000, 0xc040973f, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-20304.33", 0x200000, 0x6decfe83, ROM_SAMPLES | BRF_SND        }, // 12
};

STD_ROM_PICK(zerogunj)
STD_ROM_FN(zerogunj)

struct BurnDriver BurnDrvZerogunj = {
    "zerogunj", "zerogun", NULL, NULL, "1997",
    "Zero Gunner (Japan, Model 2B)\0", NULL, "Psikyo", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VERSHOOT, 0,
    NULL, zerogunjRomInfo, zerogunjRomName, NULL, NULL, NULL, NULL, ZerogunInputInfo, ZerogunDIPInfo,
    ZerogunInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Over Rev (Model 2C, Revision A)

static struct BurnRomInfo overrevRomDesc[] = {
    { "epr-20124a.15", 0x080000, 0x74beb8d7, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20125a.16", 0x080000, 0xdef64456, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19996.11",  0x400000, 0x21928a00, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19997.12",  0x400000, 0x2a169cab, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19994.9",   0x400000, 0xe691fbd5, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19995.10",  0x400000, 0x82a7828e, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19998.17",  0x200000, 0x6a834574, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-19999.21",  0x200000, 0xff590a2d, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-20001.27",  0x200000, 0x6ca236aa, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-20000.25",  0x200000, 0x894d8ded, ROM_TEX | BRF_GRA            }, //  9
    { "epr-18643.7",   0x020000, 0x7166fca7, BRF_OPT                      }, // 10 Comm Board
    { "epr-20002.31",  0x080000, 0x7efb069e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 11 68K Code
    { "mpr-20003.32",  0x400000, 0x149ac22b, ROM_SAMPLES | BRF_SND        }, // 12 Samples
    { "mpr-20004.34",  0x400000, 0x0b9c5410, ROM_SAMPLES | BRF_SND        }, // 13
};

STD_ROM_PICK(overrev)
STD_ROM_FN(overrev)

static INT32 OverrevInit()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 2;
    analog_layout = AN_SGT24H;
    tex_size = 0x400000;
    return DrvInit();
}

struct BurnDriver BurnDrvOverrev = {
    "overrev", NULL, NULL, NULL, "1997",
    "Over Rev (Model 2C, Revision A)\0", NULL, "Jaleco", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, overrevRomInfo, overrevRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    OverrevInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Over Rev (Model 2B, Revision B)

static struct BurnRomInfo overrevbRomDesc[] = {
    { "epr-19992b.15", 0x080000, 0x6d3e78d5, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19993b.16", 0x080000, 0x765dc9ce, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19996.11",  0x400000, 0x21928a00, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19997.12",  0x400000, 0x2a169cab, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19994.9",   0x400000, 0xe691fbd5, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19995.10",  0x400000, 0x82a7828e, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19998.17",  0x200000, 0x6a834574, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-19999.21",  0x200000, 0xff590a2d, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-20001.27",  0x200000, 0x6ca236aa, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-20000.25",  0x200000, 0x894d8ded, ROM_TEX | BRF_GRA            }, //  9
    { "epr-18643.7",   0x020000, 0x7166fca7, BRF_OPT                      }, // 10 Comm Board
    { "epr-20002.31",  0x080000, 0x7efb069e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 11 68K Code
    { "mpr-20003.32",  0x400000, 0x149ac22b, ROM_SAMPLES | BRF_SND        }, // 12 Samples
    { "mpr-20004.34",  0x400000, 0x0b9c5410, ROM_SAMPLES | BRF_SND        }, // 13
};

STD_ROM_PICK(overrevb)
STD_ROM_FN(overrevb)

struct BurnDriver BurnDrvOverrevb = {
    "overrevb", "overrev", NULL, NULL, "1997",
    "Over Rev (Model 2B, Revision B)\0", NULL, "Jaleco", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, overrevbRomInfo, overrevbRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    Sgt24hInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Over Rev (Model 2B, Revision A)

static struct BurnRomInfo overrevbaRomDesc[] = {
    { "epr-19992a.15", 0x080000, 0x68d3c8a8, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19993a.16", 0x080000, 0x9718eb58, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19996.11",  0x400000, 0x21928a00, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19997.12",  0x400000, 0x2a169cab, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19994.9",   0x400000, 0xe691fbd5, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "mpr-19995.10",  0x400000, 0x82a7828e, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19998.17",  0x200000, 0x6a834574, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-19999.21",  0x200000, 0xff590a2d, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-20001.27",  0x200000, 0x6ca236aa, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-20000.25",  0x200000, 0x894d8ded, ROM_TEX | BRF_GRA            }, //  9
    { "epr-18643.7",   0x020000, 0x7166fca7, BRF_OPT                      }, // 10 Comm Board
    { "epr-20002.31",  0x080000, 0x7efb069e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 11 68K Code
    { "mpr-20003.32",  0x400000, 0x149ac22b, ROM_SAMPLES | BRF_SND        }, // 12 Samples
    { "mpr-20004.34",  0x400000, 0x0b9c5410, ROM_SAMPLES | BRF_SND        }, // 13
};

STD_ROM_PICK(overrevba)
STD_ROM_FN(overrevba)

struct BurnDriver BurnDrvOverrevba = {
    "overrevba", "overrev", NULL, NULL, "1997",
    "Over Rev (Model 2B, Revision A)\0", NULL, "Jaleco", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, overrevbaRomInfo, overrevbaRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    Sgt24hInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Touring Car Championship (newer)

static struct BurnRomInfo stccRomDesc[] = {
    { "epr-19570.15",  0x080000, 0x9d6a1965, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19571.16",  0x080000, 0x97254d16, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19257.11",  0x400000, 0xac28ee24, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19258.12",  0x400000, 0xf5ba7d78, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "epr-19270.9",   0x080000, 0x7bd1d04e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "epr-19271.10",  0x080000, 0xd2d74f85, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19255.29",  0x200000, 0xd78bf030, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19256.30",  0x200000, 0xcb2b2d9e, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19251.17",  0x400000, 0xe06ff7ba, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19252.21",  0x400000, 0x68509993, ROM_POLY | BRF_GRA             }, //  9
    { "epr-19266.18",  0x080000, 0x41464ee2, ROM_POLY | BRF_GRA             }, // 10
    { "epr-19267.22",  0x080000, 0x780f994d, ROM_POLY | BRF_GRA             }, // 11
    { "mpr-19254.27",  0x200000, 0x1ec49c02, ROM_TEX | BRF_GRA              }, // 12 Textures
    { "mpr-19253.25",  0x200000, 0x41ba79fb, ROM_TEX | BRF_GRA              }, // 13
    { "epr-19269.28",  0x080000, 0x01881121, ROM_TEX | BRF_GRA              }, // 14
    { "epr-19268.26",  0x080000, 0xbc4e081c, ROM_TEX | BRF_GRA              }, // 15
    { "epr-19274.31",  0x020000, 0x2dcc08ae, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 16 68K Code
    { "mpr-19259.32",  0x400000, 0x4d55dbfc, ROM_SAMPLES | BRF_SND          }, // 17 Samples
    { "mpr-19261.34",  0x400000, 0xb88878ff, ROM_SAMPLES | BRF_SND          }, // 18
    { "epr-19275.2s",  0x020000, 0xee809d3f, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 19 DSB Z80 Code
    { "mpr-19262.57s", 0x200000, 0x922aed7a, ROM_DSBMPEG | BRF_SND          }, // 20 DSB MPEG Data
    { "mpr-19263.58s", 0x200000, 0xa256f4cd, ROM_DSBMPEG | BRF_SND          }, // 21
    { "mpr-19264.59s", 0x200000, 0xb6c51d0f, ROM_DSBMPEG | BRF_SND          }, // 22
    { "mpr-19265.60s", 0x200000, 0x7d98700a, ROM_DSBMPEG | BRF_SND          }, // 23
    { "epr-18643a.7",  0x020000, 0xb5e048ec, BRF_OPT                        }, // 24 Comm Board
    { "epr-18261.ic9", 0x010000, 0x0c7fac58, BRF_OPT                        }, // 25 Drive Board
};

STD_ROM_PICK(stcc)
STD_ROM_FN(stcc)

static INT32 StccInit()
{
    board_2a = 1;
    board_2c = 1;
    has_dsb = 1;
    data_mirror = 1;
    analog_layout = AN_INDY500;
    poly_mirror = 0x100000;
    tex_size = 0x400000;
    tex_size_hi = 0x100000;
    return DrvInit();
}

struct BurnDriver BurnDrvStcc = {
    "stcc", NULL, NULL, NULL, "1996",
    "Sega Touring Car Championship (newer)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, stccRomInfo, stccRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    StccInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Touring Car Championship (Revision A)

static struct BurnRomInfo stccaRomDesc[] = {
    { "epr-19272a.15", 0x080000, 0x20cedd05, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19273a.16", 0x080000, 0x1b0ab4d6, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19257.11",  0x400000, 0xac28ee24, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19258.12",  0x400000, 0xf5ba7d78, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "epr-19270.9",   0x080000, 0x7bd1d04e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "epr-19271.10",  0x080000, 0xd2d74f85, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19255.29",  0x200000, 0xd78bf030, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19256.30",  0x200000, 0xcb2b2d9e, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19251.17",  0x400000, 0xe06ff7ba, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19252.21",  0x400000, 0x68509993, ROM_POLY | BRF_GRA             }, //  9
    { "epr-19266.18",  0x080000, 0x41464ee2, ROM_POLY | BRF_GRA             }, // 10
    { "epr-19267.22",  0x080000, 0x780f994d, ROM_POLY | BRF_GRA             }, // 11
    { "mpr-19254.27",  0x200000, 0x1ec49c02, ROM_TEX | BRF_GRA              }, // 12 Textures
    { "mpr-19253.25",  0x200000, 0x41ba79fb, ROM_TEX | BRF_GRA              }, // 13
    { "epr-19269.28",  0x080000, 0x01881121, ROM_TEX | BRF_GRA              }, // 14
    { "epr-19268.26",  0x080000, 0xbc4e081c, ROM_TEX | BRF_GRA              }, // 15
    { "epr-19274.31",  0x020000, 0x2dcc08ae, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 16 68K Code
    { "mpr-19259.32",  0x400000, 0x4d55dbfc, ROM_SAMPLES | BRF_SND          }, // 17 Samples
    { "mpr-19261.34",  0x400000, 0xb88878ff, ROM_SAMPLES | BRF_SND          }, // 18
    { "epr-19275.2s",  0x020000, 0xee809d3f, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 19 DSB Z80 Code
    { "mpr-19262.57s", 0x200000, 0x922aed7a, ROM_DSBMPEG | BRF_SND          }, // 20 DSB MPEG Data
    { "mpr-19263.58s", 0x200000, 0xa256f4cd, ROM_DSBMPEG | BRF_SND          }, // 21
    { "mpr-19264.59s", 0x200000, 0xb6c51d0f, ROM_DSBMPEG | BRF_SND          }, // 22
    { "mpr-19265.60s", 0x200000, 0x7d98700a, ROM_DSBMPEG | BRF_SND          }, // 23
    { "epr-18643a.7",  0x020000, 0xb5e048ec, BRF_OPT                        }, // 24 Comm Board
    { "epr-18261.ic9", 0x010000, 0x0c7fac58, BRF_OPT                        }, // 25 Drive Board
};

STD_ROM_PICK(stcca)
STD_ROM_FN(stcca)

struct BurnDriver BurnDrvStcca = {
    "stcca", "stcc", NULL, NULL, "1996",
    "Sega Touring Car Championship (Revision A)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, stccaRomInfo, stccaRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    StccInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Touring Car Championship (Revision B)

static struct BurnRomInfo stccbRomDesc[] = {
    { "epr-19272b.15", 0x080000, 0xefdfb625, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19273b.16", 0x080000, 0x61a357d9, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19257.11",  0x400000, 0xac28ee24, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19258.12",  0x400000, 0xf5ba7d78, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "epr-19270.9",   0x080000, 0x7bd1d04e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "epr-19271.10",  0x080000, 0xd2d74f85, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19255.29",  0x200000, 0xd78bf030, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19256.30",  0x200000, 0xcb2b2d9e, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19251.17",  0x400000, 0xe06ff7ba, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19252.21",  0x400000, 0x68509993, ROM_POLY | BRF_GRA             }, //  9
    { "epr-19266.18",  0x080000, 0x41464ee2, ROM_POLY | BRF_GRA             }, // 10
    { "epr-19267.22",  0x080000, 0x780f994d, ROM_POLY | BRF_GRA             }, // 11
    { "mpr-19254.27",  0x200000, 0x1ec49c02, ROM_TEX | BRF_GRA              }, // 12 Textures
    { "mpr-19253.25",  0x200000, 0x41ba79fb, ROM_TEX | BRF_GRA              }, // 13
    { "epr-19269.28",  0x080000, 0x01881121, ROM_TEX | BRF_GRA              }, // 14
    { "epr-19268.26",  0x080000, 0xbc4e081c, ROM_TEX | BRF_GRA              }, // 15
    { "epr-19274.31",  0x020000, 0x2dcc08ae, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 16 68K Code
    { "mpr-19259.32",  0x400000, 0x4d55dbfc, ROM_SAMPLES | BRF_SND          }, // 17 Samples
    { "mpr-19261.34",  0x400000, 0xb88878ff, ROM_SAMPLES | BRF_SND          }, // 18
    { "epr-19275.2s",  0x020000, 0xee809d3f, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 19 DSB Z80 Code
    { "mpr-19262.57s", 0x200000, 0x922aed7a, ROM_DSBMPEG | BRF_SND          }, // 20 DSB MPEG Data
    { "mpr-19263.58s", 0x200000, 0xa256f4cd, ROM_DSBMPEG | BRF_SND          }, // 21
    { "mpr-19264.59s", 0x200000, 0xb6c51d0f, ROM_DSBMPEG | BRF_SND          }, // 22
    { "mpr-19265.60s", 0x200000, 0x7d98700a, ROM_DSBMPEG | BRF_SND          }, // 23
    { "epr-18643a.7",  0x020000, 0xb5e048ec, BRF_OPT                        }, // 24 Comm Board
    { "epr-18261.ic9", 0x010000, 0x0c7fac58, BRF_OPT                        }, // 25 Drive Board
};

STD_ROM_PICK(stccb)
STD_ROM_FN(stccb)

struct BurnDriver BurnDrvStccb = {
    "stccb", "stcc", NULL, NULL, "1996",
    "Sega Touring Car Championship (Revision B)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, stccbRomInfo, stccbRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    StccInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Touring Car Championship

static struct BurnRomInfo stccoRomDesc[] = {
    { "epr-19272.15",  0x080000, 0x2583f15d, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19273.16",  0x080000, 0x26da4755, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19257.11",  0x400000, 0xac28ee24, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19258.12",  0x400000, 0xf5ba7d78, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "epr-19270.9",   0x080000, 0x7bd1d04e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "epr-19271.10",  0x080000, 0xd2d74f85, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19255.29",  0x200000, 0xd78bf030, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19256.30",  0x200000, 0xcb2b2d9e, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19251.17",  0x400000, 0xe06ff7ba, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19252.21",  0x400000, 0x68509993, ROM_POLY | BRF_GRA             }, //  9
    { "epr-19266.18",  0x080000, 0x41464ee2, ROM_POLY | BRF_GRA             }, // 10
    { "epr-19267.22",  0x080000, 0x780f994d, ROM_POLY | BRF_GRA             }, // 11
    { "mpr-19254.27",  0x200000, 0x1ec49c02, ROM_TEX | BRF_GRA              }, // 12 Textures
    { "mpr-19253.25",  0x200000, 0x41ba79fb, ROM_TEX | BRF_GRA              }, // 13
    { "epr-19269.28",  0x080000, 0x01881121, ROM_TEX | BRF_GRA              }, // 14
    { "epr-19268.26",  0x080000, 0xbc4e081c, ROM_TEX | BRF_GRA              }, // 15
    { "epr-19274.31",  0x020000, 0x2dcc08ae, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 16 68K Code
    { "mpr-19259.32",  0x400000, 0x4d55dbfc, ROM_SAMPLES | BRF_SND          }, // 17 Samples
    { "mpr-19261.34",  0x400000, 0xb88878ff, ROM_SAMPLES | BRF_SND          }, // 18
    { "epr-19275.2s",  0x020000, 0xee809d3f, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 19 DSB Z80 Code
    { "mpr-19262.57s", 0x200000, 0x922aed7a, ROM_DSBMPEG | BRF_SND          }, // 20 DSB MPEG Data
    { "mpr-19263.58s", 0x200000, 0xa256f4cd, ROM_DSBMPEG | BRF_SND          }, // 21
    { "mpr-19264.59s", 0x200000, 0xb6c51d0f, ROM_DSBMPEG | BRF_SND          }, // 22
    { "mpr-19265.60s", 0x200000, 0x7d98700a, ROM_DSBMPEG | BRF_SND          }, // 23
    { "epr-18643a.7",  0x020000, 0xb5e048ec, BRF_OPT                        }, // 24 Comm Board
    { "epr-18261.ic9", 0x010000, 0x0c7fac58, BRF_OPT                        }, // 25 Drive Board
};

STD_ROM_PICK(stcco)
STD_ROM_FN(stcco)

struct BurnDriver BurnDrvStcco = {
    "stcco", "stcc", NULL, NULL, "1996",
    "Sega Touring Car Championship\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, stccoRomInfo, stccoRomName, NULL, NULL, NULL, NULL, Indy500InputInfo, Indy500DIPInfo,
    StccInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// The House of the Dead (Revision A)

static struct BurnRomInfo hotdRomDesc[] = {
    { "epr-19696a.15", 0x080000, 0x42adc32e, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19697a.16", 0x080000, 0x1e247cd5, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-19694.13",  0x080000, 0xe85ca1a3, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-19695.14",  0x080000, 0xcd52b461, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19704.11",  0x400000, 0xaa80dbb0, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-19705.12",  0x400000, 0xf906843b, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-19702.9",   0x400000, 0xfc8aa3b7, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-19703.10",  0x400000, 0x208d993d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19700.7",   0x400000, 0x0558cfd3, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "mpr-19701.8",   0x400000, 0x224a8929, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9
    { "epr-19698.5",   0x080000, 0xe7a7b6ea, ROM_DATA | BRF_PRG | BRF_ESS  }, // 10
    { "epr-19699.6",   0x080000, 0x8160b3d9, ROM_DATA | BRF_PRG | BRF_ESS  }, // 11
    { "epr-19707.29",  0x080000, 0x384fd133, ROM_COPRO | BRF_PRG | BRF_ESS }, // 12 Copro Data
    { "epr-19706.30",  0x080000, 0x1277531c, ROM_COPRO | BRF_PRG | BRF_ESS }, // 13
    { "mpr-19715.17",  0x400000, 0x3ff7dda7, ROM_POLY | BRF_GRA            }, // 14 Polygons
    { "mpr-19711.21",  0x400000, 0x080d13f1, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-19714.18",  0x400000, 0x3e55ab49, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-19710.22",  0x400000, 0x80df1036, ROM_POLY | BRF_GRA            }, // 17
    { "mpr-19713.19",  0x400000, 0x4d092cd3, ROM_POLY | BRF_GRA            }, // 18
    { "mpr-19709.23",  0x400000, 0xd08937bf, ROM_POLY | BRF_GRA            }, // 19
    { "mpr-19712.20",  0x400000, 0x41577943, ROM_POLY | BRF_GRA            }, // 20
    { "mpr-19708.24",  0x400000, 0x5cb790f2, ROM_POLY | BRF_GRA            }, // 21
    { "mpr-19718.27",  0x400000, 0xa9de5924, ROM_TEX | BRF_GRA             }, // 22 Textures
    { "mpr-19716.25",  0x400000, 0x45c7dcce, ROM_TEX | BRF_GRA             }, // 23
    { "mpr-19719.28",  0x400000, 0x838f8343, ROM_TEX | BRF_GRA             }, // 24
    { "mpr-19717.26",  0x400000, 0x393e440b, ROM_TEX | BRF_GRA             }, // 25
    { "epr-19720.31",  0x080000, 0xb367d21d, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 26 68K Code
    { "mpr-19721.32",  0x400000, 0xf5d8fa9a, ROM_SAMPLES | BRF_SND         }, // 27 Samples
    { "mpr-19722.34",  0x400000, 0xa56fa539, ROM_SAMPLES | BRF_SND         }, // 28
};

STD_ROM_PICK(hotd)
STD_ROM_FN(hotd)

static INT32 HotdInit()
{
    board_2a = 1;
    board_2c = 1;
    gun_game = 5;
    data_mirror = 1;
    return DrvInit();
}

struct BurnDriver BurnDrvHotd = {
    "hotd", NULL, NULL, NULL, "1997",
    "The House of the Dead (Revision A)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, hotdRomInfo, hotdRomName, NULL, NULL, NULL, NULL, Vcop2InputInfo, Vcop2DIPInfo,
    HotdInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// The House of the Dead

static struct BurnRomInfo hotdoRomDesc[] = {
    { "epr-19696.15", 0x080000, 0x03da5623, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19697.16", 0x080000, 0xa9722d87, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-19694.13", 0x080000, 0xe85ca1a3, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-19695.14", 0x080000, 0xcd52b461, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19704.11", 0x400000, 0xaa80dbb0, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-19705.12", 0x400000, 0xf906843b, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-19702.9",  0x400000, 0xfc8aa3b7, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-19703.10", 0x400000, 0x208d993d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19700.7",  0x400000, 0x0558cfd3, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "mpr-19701.8",  0x400000, 0x224a8929, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9
    { "epr-19698.5",  0x080000, 0xe7a7b6ea, ROM_DATA | BRF_PRG | BRF_ESS  }, // 10
    { "epr-19699.6",  0x080000, 0x8160b3d9, ROM_DATA | BRF_PRG | BRF_ESS  }, // 11
    { "epr-19707.29", 0x080000, 0x384fd133, ROM_COPRO | BRF_PRG | BRF_ESS }, // 12 Copro Data
    { "epr-19706.30", 0x080000, 0x1277531c, ROM_COPRO | BRF_PRG | BRF_ESS }, // 13
    { "mpr-19715.17", 0x400000, 0x3ff7dda7, ROM_POLY | BRF_GRA            }, // 14 Polygons
    { "mpr-19711.21", 0x400000, 0x080d13f1, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-19714.18", 0x400000, 0x3e55ab49, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-19710.22", 0x400000, 0x80df1036, ROM_POLY | BRF_GRA            }, // 17
    { "mpr-19713.19", 0x400000, 0x4d092cd3, ROM_POLY | BRF_GRA            }, // 18
    { "mpr-19709.23", 0x400000, 0xd08937bf, ROM_POLY | BRF_GRA            }, // 19
    { "mpr-19712.20", 0x400000, 0x41577943, ROM_POLY | BRF_GRA            }, // 20
    { "mpr-19708.24", 0x400000, 0x5cb790f2, ROM_POLY | BRF_GRA            }, // 21
    { "mpr-19718.27", 0x400000, 0xa9de5924, ROM_TEX | BRF_GRA             }, // 22 Textures
    { "mpr-19716.25", 0x400000, 0x45c7dcce, ROM_TEX | BRF_GRA             }, // 23
    { "mpr-19719.28", 0x400000, 0x838f8343, ROM_TEX | BRF_GRA             }, // 24
    { "mpr-19717.26", 0x400000, 0x393e440b, ROM_TEX | BRF_GRA             }, // 25
    { "epr-19720.31", 0x080000, 0xb367d21d, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 26 68K Code
    { "mpr-19721.32", 0x400000, 0xf5d8fa9a, ROM_SAMPLES | BRF_SND         }, // 27 Samples
    { "mpr-19722.34", 0x400000, 0xa56fa539, ROM_SAMPLES | BRF_SND         }, // 28
};

STD_ROM_PICK(hotdo)
STD_ROM_FN(hotdo)

struct BurnDriver BurnDrvHotdo = {
    "hotdo", "hotd", NULL, NULL, "1997",
    "The House of the Dead\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, hotdoRomInfo, hotdoRomName, NULL, NULL, NULL, NULL, Vcop2InputInfo, Vcop2DIPInfo,
    HotdInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// The House of the Dead (prototype)

static struct BurnRomInfo hotdpRomDesc[] = {
    { "prg0.15",    0x080000, 0x548ed10a, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "prg1.16",    0x080000, 0xf43bb51f, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "dat0.11",    0x400000, 0x8d40fc82, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "dat1.12",    0x400000, 0x63e04c15, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "dat2.9",     0x400000, 0x2aa9e4b9, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "dat3.10",    0x400000, 0x356d348b, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "dat4.7",     0x400000, 0x7ec403f6, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "dat5.8",     0x400000, 0x592fac50, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "copro0.29",  0x200000, 0xfc2380f5, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "copro1.30",  0x200000, 0xe6ae8f3c, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "tgp0.17",    0x400000, 0xb458ec9b, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "tgp1.21",    0x400000, 0x4b250500, ROM_POLY | BRF_GRA            }, // 11
    { "tgp2.18",    0x400000, 0x17f68d25, ROM_POLY | BRF_GRA            }, // 12
    { "tgp3.22",    0x400000, 0xcaff1d48, ROM_POLY | BRF_GRA            }, // 13
    { "tgp4.19",    0x400000, 0x8854f204, ROM_POLY | BRF_GRA            }, // 14
    { "tgp5.23",    0x400000, 0x29f311f3, ROM_POLY | BRF_GRA            }, // 15
    { "tex1.27",    0x400000, 0xeea00bdf, ROM_TEX | BRF_GRA             }, // 16 Textures
    { "tex0.25",    0x400000, 0xfb10366a, ROM_TEX | BRF_GRA             }, // 17
    { "tex3.28",    0x400000, 0x9a61d7e8, ROM_TEX | BRF_GRA             }, // 18
    { "tex2.26",    0x400000, 0x84ec2923, ROM_TEX | BRF_GRA             }, // 19
    { "sndpgm0.31", 0x080000, 0x30accd2e, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 20 68K Code
    { "sound1.32",  0x200000, 0xe0a8dd56, ROM_SAMPLES | BRF_SND         }, // 21 Samples
    { "sound2.33",  0x200000, 0xa517834f, ROM_SAMPLES | BRF_SND         }, // 22
    { "sound3.34",  0x200000, 0xf0c529bb, ROM_SAMPLES | BRF_SND         }, // 23
    { "sound4.35",  0x200000, 0x3ad48d53, ROM_SAMPLES | BRF_SND         }, // 24
};

STD_ROM_PICK(hotdp)
STD_ROM_FN(hotdp)

struct BurnDriver BurnDrvHotdp = {
    "hotdp", "hotd", NULL, NULL, "1997",
    "The House of the Dead (prototype)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE | BDF_PROTOTYPE, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, hotdpRomInfo, hotdpRomName, NULL, NULL, NULL, NULL, Vcop2InputInfo, Vcop2DIPInfo,
    HotdInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Top Skater (Export, Revision A)

static struct BurnRomInfo topskatrRomDesc[] = {
    { "epr-19755a.15", 0x080000, 0xb80633b9, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19756a.16", 0x080000, 0x472046a2, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19735.11",  0x400000, 0x8e509266, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19736.12",  0x400000, 0x094e0a0d, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "mpr-19737.9",   0x400000, 0x281a7dde, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "mpr-19738.10",  0x400000, 0xf688327e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19743.29",  0x200000, 0xd41a41bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19744.30",  0x200000, 0x84f203bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19741.17",  0x200000, 0x111a6e29, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19742.21",  0x200000, 0x28510aff, ROM_POLY | BRF_GRA             }, //  9
    { "mpr-19740.27",  0x400000, 0xb20f508b, ROM_TEX | BRF_GRA              }, // 10 Textures
    { "mpr-19739.25",  0x400000, 0x8120cfd8, ROM_TEX | BRF_GRA              }, // 11
    { "mpr-19759.31",  0x080000, 0x573530f2, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 12 68K Code
    { "mpr-19745.32",  0x400000, 0x7082a0af, ROM_SAMPLES | BRF_SND          }, // 13 Samples
    { "mpr-19746.34",  0x400000, 0x657b5977, ROM_SAMPLES | BRF_SND          }, // 14
    { "mpr-19760.2s",  0x020000, 0x2e41ca15, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 15 DSB 68K Code
    { "mpr-19747.18s", 0x400000, 0x6e895aaa, ROM_DSBMPEG | BRF_SND          }, // 16 DSB MPEG Data
    { "mpr-19748.20s", 0x400000, 0xfcd74de3, ROM_DSBMPEG | BRF_SND          }, // 17
    { "mpr-19749.22s", 0x400000, 0x842ca1eb, ROM_DSBMPEG | BRF_SND          }, // 18
    { "mpr-19750.24s", 0x400000, 0xcd95d0bf, ROM_DSBMPEG | BRF_SND          }, // 19
};

STD_ROM_PICK(topskatr)
STD_ROM_FN(topskatr)

static INT32 TopskatrInit()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 2;
    analog_layout = AN_TOPSKATR;
    geo_compact = 1;
    has_dsb = 2;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvTopskatr = {
    "topskatr", NULL, NULL, NULL, "1997",
    "Top Skater (Export, Revision A)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, topskatrRomInfo, topskatrRomName, NULL, NULL, NULL, NULL, TopskatrInputInfo, TopskatrDIPInfo,
    TopskatrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Top Skater (USA, Revision A)

static struct BurnRomInfo topskatruRomDesc[] = {
    { "epr-19753a.15", 0x080000, 0x3b3028de, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19754a.16", 0x080000, 0x17535b98, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19735.11",  0x400000, 0x8e509266, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19736.12",  0x400000, 0x094e0a0d, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "mpr-19737.9",   0x400000, 0x281a7dde, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "mpr-19738.10",  0x400000, 0xf688327e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19743.29",  0x200000, 0xd41a41bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19744.30",  0x200000, 0x84f203bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19741.17",  0x200000, 0x111a6e29, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19742.21",  0x200000, 0x28510aff, ROM_POLY | BRF_GRA             }, //  9
    { "mpr-19740.27",  0x400000, 0xb20f508b, ROM_TEX | BRF_GRA              }, // 10 Textures
    { "mpr-19739.25",  0x400000, 0x8120cfd8, ROM_TEX | BRF_GRA              }, // 11
    { "mpr-19759.31",  0x080000, 0x573530f2, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 12 68K Code
    { "mpr-19745.32",  0x400000, 0x7082a0af, ROM_SAMPLES | BRF_SND          }, // 13 Samples
    { "mpr-19746.34",  0x400000, 0x657b5977, ROM_SAMPLES | BRF_SND          }, // 14
    { "mpr-19760.2s",  0x020000, 0x2e41ca15, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 15 DSB 68K Code
    { "mpr-19747.18s", 0x400000, 0x6e895aaa, ROM_DSBMPEG | BRF_SND          }, // 16 DSB MPEG Data
    { "mpr-19748.20s", 0x400000, 0xfcd74de3, ROM_DSBMPEG | BRF_SND          }, // 17
    { "mpr-19749.22s", 0x400000, 0x842ca1eb, ROM_DSBMPEG | BRF_SND          }, // 18
    { "mpr-19750.24s", 0x400000, 0xcd95d0bf, ROM_DSBMPEG | BRF_SND          }, // 19
};

STD_ROM_PICK(topskatru)
STD_ROM_FN(topskatru)

struct BurnDriver BurnDrvTopskatru = {
    "topskatru", "topskatr", NULL, NULL, "1997",
    "Top Skater (USA, Revision A)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, topskatruRomInfo, topskatruRomName, NULL, NULL, NULL, NULL, TopskatrInputInfo, TopskatrDIPInfo,
    TopskatrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Top Skater (USA)

static struct BurnRomInfo topskatruoRomDesc[] = {
    { "epr-19753.15",  0x080000, 0x179a0954, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19754.16",  0x080000, 0xa4c62e01, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19735.11",  0x400000, 0x8e509266, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19736.12",  0x400000, 0x094e0a0d, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "mpr-19737.9",   0x400000, 0x281a7dde, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "mpr-19738.10",  0x400000, 0xf688327e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19743.29",  0x200000, 0xd41a41bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19744.30",  0x200000, 0x84f203bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19741.17",  0x200000, 0x111a6e29, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19742.21",  0x200000, 0x28510aff, ROM_POLY | BRF_GRA             }, //  9
    { "mpr-19740.27",  0x400000, 0xb20f508b, ROM_TEX | BRF_GRA              }, // 10 Textures
    { "mpr-19739.25",  0x400000, 0x8120cfd8, ROM_TEX | BRF_GRA              }, // 11
    { "mpr-19759.31",  0x080000, 0x573530f2, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 12 68K Code
    { "mpr-19745.32",  0x400000, 0x7082a0af, ROM_SAMPLES | BRF_SND          }, // 13 Samples
    { "mpr-19746.34",  0x400000, 0x657b5977, ROM_SAMPLES | BRF_SND          }, // 14
    { "mpr-19760.2s",  0x020000, 0x2e41ca15, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 15 DSB 68K Code
    { "mpr-19747.18s", 0x400000, 0x6e895aaa, ROM_DSBMPEG | BRF_SND          }, // 16 DSB MPEG Data
    { "mpr-19748.20s", 0x400000, 0xfcd74de3, ROM_DSBMPEG | BRF_SND          }, // 17
    { "mpr-19749.22s", 0x400000, 0x842ca1eb, ROM_DSBMPEG | BRF_SND          }, // 18
    { "mpr-19750.24s", 0x400000, 0xcd95d0bf, ROM_DSBMPEG | BRF_SND          }, // 19
};

STD_ROM_PICK(topskatruo)
STD_ROM_FN(topskatruo)

struct BurnDriver BurnDrvTopskatruo = {
    "topskatruo", "topskatr", NULL, NULL, "1997",
    "Top Skater (USA)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, topskatruoRomInfo, topskatruoRomName, NULL, NULL, NULL, NULL, TopskatrInputInfo, TopskatrDIPInfo,
    TopskatrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Top Skater (Japan)

static struct BurnRomInfo topskatrjRomDesc[] = {
    { "epr-19751.15",  0x080000, 0xd615a15f, ROM_I960 | BRF_PRG | BRF_ESS   }, //  0 i960 Code
    { "epr-19752.16",  0x080000, 0x42f0ba8b, ROM_I960 | BRF_PRG | BRF_ESS   }, //  1
    { "mpr-19735.11",  0x400000, 0x8e509266, ROM_DATA | BRF_PRG | BRF_ESS   }, //  2 Main Data
    { "mpr-19736.12",  0x400000, 0x094e0a0d, ROM_DATA | BRF_PRG | BRF_ESS   }, //  3
    { "mpr-19737.9",   0x400000, 0x281a7dde, ROM_DATA | BRF_PRG | BRF_ESS   }, //  4
    { "mpr-19738.10",  0x400000, 0xf688327e, ROM_DATA | BRF_PRG | BRF_ESS   }, //  5
    { "mpr-19743.29",  0x200000, 0xd41a41bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  6 Copro Data
    { "mpr-19744.30",  0x200000, 0x84f203bf, ROM_COPRO | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19741.17",  0x200000, 0x111a6e29, ROM_POLY | BRF_GRA             }, //  8 Polygons
    { "mpr-19742.21",  0x200000, 0x28510aff, ROM_POLY | BRF_GRA             }, //  9
    { "mpr-19740.27",  0x400000, 0xb20f508b, ROM_TEX | BRF_GRA              }, // 10 Textures
    { "mpr-19739.25",  0x400000, 0x8120cfd8, ROM_TEX | BRF_GRA              }, // 11
    { "mpr-19759.31",  0x080000, 0x573530f2, ROM_SCSP | BRF_PRG | BRF_ESS   }, // 12 68K Code
    { "mpr-19745.32",  0x400000, 0x7082a0af, ROM_SAMPLES | BRF_SND          }, // 13 Samples
    { "mpr-19746.34",  0x400000, 0x657b5977, ROM_SAMPLES | BRF_SND          }, // 14
    { "mpr-19760.2s",  0x020000, 0x2e41ca15, ROM_DSBPRG | BRF_PRG | BRF_ESS }, // 15 DSB 68K Code
    { "mpr-19747.18s", 0x400000, 0x6e895aaa, ROM_DSBMPEG | BRF_SND          }, // 16 DSB MPEG Data
    { "mpr-19748.20s", 0x400000, 0xfcd74de3, ROM_DSBMPEG | BRF_SND          }, // 17
    { "mpr-19749.22s", 0x400000, 0x842ca1eb, ROM_DSBMPEG | BRF_SND          }, // 18
    { "mpr-19750.24s", 0x400000, 0xcd95d0bf, ROM_DSBMPEG | BRF_SND          }, // 19
};

STD_ROM_PICK(topskatrj)
STD_ROM_FN(topskatrj)

struct BurnDriver BurnDrvTopskatrj = {
    "topskatrj", "topskatr", NULL, NULL, "1997",
    "Top Skater (Japan)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 1, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, topskatrjRomInfo, topskatrjRomName, NULL, NULL, NULL, NULL, TopskatrInputInfo, TopskatrDIPInfo,
    TopskatrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dynamite Cop (Export, Model 2A)

static struct BurnRomInfo dynamcopRomDesc[] = {
    { "epr-20930.12",  0x080000, 0xb8fc8ff7, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20931.13",  0x080000, 0x89d13f88, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-20932.14",  0x080000, 0x618a68bf, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-20933.15",  0x080000, 0x13abe49c, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20797.10",  0x400000, 0x87bab1e4, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-20798.11",  0x400000, 0x40dd752b, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20795.8",   0x400000, 0x0ef85e12, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-20796.9",   0x400000, 0x870139cb, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-20793.6",   0x400000, 0x42ea08f8, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-20794.7",   0x400000, 0x8e5cd1db, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-20791.4",   0x400000, 0x4883d0df, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-20792.5",   0x400000, 0x47becfa2, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-20799.16",  0x400000, 0x424571bf, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-20803.20",  0x400000, 0x61a8ad52, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-20800.17",  0x400000, 0x3c2ee808, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-20804.21",  0x400000, 0x03b35cb8, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-20801.18",  0x400000, 0xc6914173, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-20805.22",  0x400000, 0xf6605ede, ROM_POLY | BRF_GRA           }, // 17
    { "mpr-20802.19",  0x400000, 0xd11b5267, ROM_POLY | BRF_GRA           }, // 18
    { "mpr-20806.23",  0x400000, 0x0c942073, ROM_POLY | BRF_GRA           }, // 19
    { "mpr-20809.25",  0x400000, 0x3b7b4622, ROM_TEX | BRF_GRA            }, // 20 Textures
    { "mpr-20807.24",  0x400000, 0x1241e0f2, ROM_TEX | BRF_GRA            }, // 21
    { "mpr-20810.27",  0x400000, 0x838a10a7, ROM_TEX | BRF_GRA            }, // 22
    { "mpr-20808.26",  0x400000, 0x706bd495, ROM_TEX | BRF_GRA            }, // 23
    { "epr-20811.30",  0x080000, 0xa154b83e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 24 68K Code
    { "mpr-20812.31",  0x200000, 0x695b6088, ROM_SAMPLES | BRF_SND        }, // 25 Samples
    { "mpr-20813.32",  0x200000, 0x1908679c, ROM_SAMPLES | BRF_SND        }, // 26
    { "mpr-20814.36",  0x200000, 0xe8ebc74c, ROM_SAMPLES | BRF_SND        }, // 27
    { "mpr-20815.37",  0x200000, 0x1b5aaae4, ROM_SAMPLES | BRF_SND        }, // 28
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 29 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 30
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 31 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 32
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 33 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 34
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 35 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 36
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 37
};

STD_ROM_PICK(dynamcop)
STD_ROM_FN(dynamcop)

static INT32 DynamcopInit()
{
    board_2a = 1;
    data_mirror = 2;
    prot_5881 = 0x2c2a4a93;
    return DrvInit();
}

struct BurnDriver BurnDrvDynamcop = {
    "dynamcop", NULL, NULL, NULL, "1998",
    "Dynamite Cop (Export, Model 2A)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SCRFIGHT, 0,
    NULL, dynamcopRomInfo, dynamcopRomName, NULL, NULL, NULL, NULL, DynamcopInputInfo, Vf2DIPInfo,
    DynamcopInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dynamite Deka 2 (Japan, Model 2A)

static struct BurnRomInfo dyndeka2RomDesc[] = {
    { "epr-20922.12",  0x080000, 0x0a8b5604, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20923.13",  0x080000, 0x83be73d4, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-20924.14",  0x080000, 0x618a68bf, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-20925.15",  0x080000, 0x13abe49c, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20797.10",  0x400000, 0x87bab1e4, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-20798.11",  0x400000, 0x40dd752b, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20795.8",   0x400000, 0x0ef85e12, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-20796.9",   0x400000, 0x870139cb, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-20793.6",   0x400000, 0x42ea08f8, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-20794.7",   0x400000, 0x8e5cd1db, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-20791.4",   0x400000, 0x4883d0df, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-20792.5",   0x400000, 0x47becfa2, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-20799.16",  0x400000, 0x424571bf, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-20803.20",  0x400000, 0x61a8ad52, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-20800.17",  0x400000, 0x3c2ee808, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-20804.21",  0x400000, 0x03b35cb8, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-20801.18",  0x400000, 0xc6914173, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-20805.22",  0x400000, 0xf6605ede, ROM_POLY | BRF_GRA           }, // 17
    { "mpr-20802.19",  0x400000, 0xd11b5267, ROM_POLY | BRF_GRA           }, // 18
    { "mpr-20806.23",  0x400000, 0x0c942073, ROM_POLY | BRF_GRA           }, // 19
    { "mpr-20809.25",  0x400000, 0x3b7b4622, ROM_TEX | BRF_GRA            }, // 20 Textures
    { "mpr-20807.24",  0x400000, 0x1241e0f2, ROM_TEX | BRF_GRA            }, // 21
    { "mpr-20810.27",  0x400000, 0x838a10a7, ROM_TEX | BRF_GRA            }, // 22
    { "mpr-20808.26",  0x400000, 0x706bd495, ROM_TEX | BRF_GRA            }, // 23
    { "epr-20811.30",  0x080000, 0xa154b83e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 24 68K Code
    { "mpr-20812.31",  0x200000, 0x695b6088, ROM_SAMPLES | BRF_SND        }, // 25 Samples
    { "mpr-20813.32",  0x200000, 0x1908679c, ROM_SAMPLES | BRF_SND        }, // 26
    { "mpr-20814.36",  0x200000, 0xe8ebc74c, ROM_SAMPLES | BRF_SND        }, // 27
    { "mpr-20815.37",  0x200000, 0x1b5aaae4, ROM_SAMPLES | BRF_SND        }, // 28
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 29 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 30
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 31 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 32
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 33 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 34
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 35 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 36
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 37
};

STD_ROM_PICK(dyndeka2)
STD_ROM_FN(dyndeka2)

struct BurnDriver BurnDrvDyndeka2 = {
    "dyndeka2", "dynamcop", NULL, NULL, "1998",
    "Dynamite Deka 2 (Japan, Model 2A)\0", NULL, "Sega", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SCRFIGHT, 0,
    NULL, dyndeka2RomInfo, dyndeka2RomName, NULL, NULL, NULL, NULL, DynamcopInputInfo, Vf2DIPInfo,
    DynamcopInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dynamite Cop (Export, Model 2B)

static struct BurnRomInfo dynamcopbRomDesc[] = {
    { "epr-20944.15", 0x080000, 0x29b142f2, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20945.16", 0x080000, 0xc495912e, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-20942.13", 0x080000, 0x618a68bf, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-20943.14", 0x080000, 0x13abe49c, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20797.10", 0x400000, 0x87bab1e4, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-20798.11", 0x400000, 0x40dd752b, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20795.8",  0x400000, 0x0ef85e12, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-20796.9",  0x400000, 0x870139cb, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-20793.6",  0x400000, 0x42ea08f8, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-20794.7",  0x400000, 0x8e5cd1db, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-20791.4",  0x400000, 0x4883d0df, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-20792.5",  0x400000, 0x47becfa2, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-20799.16", 0x400000, 0x424571bf, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-20803.20", 0x400000, 0x61a8ad52, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-20800.17", 0x400000, 0x3c2ee808, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-20804.21", 0x400000, 0x03b35cb8, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-20801.18", 0x400000, 0xc6914173, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-20805.22", 0x400000, 0xf6605ede, ROM_POLY | BRF_GRA           }, // 17
    { "mpr-20802.19", 0x400000, 0xd11b5267, ROM_POLY | BRF_GRA           }, // 18
    { "mpr-20806.23", 0x400000, 0x0c942073, ROM_POLY | BRF_GRA           }, // 19
    { "mpr-20809.25", 0x400000, 0x3b7b4622, ROM_TEX | BRF_GRA            }, // 20 Textures
    { "mpr-20807.24", 0x400000, 0x1241e0f2, ROM_TEX | BRF_GRA            }, // 21
    { "mpr-20810.27", 0x400000, 0x838a10a7, ROM_TEX | BRF_GRA            }, // 22
    { "mpr-20808.26", 0x400000, 0x706bd495, ROM_TEX | BRF_GRA            }, // 23
    { "epr-20811.30", 0x080000, 0xa154b83e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 24 68K Code
    { "mpr-20812.31", 0x200000, 0x695b6088, ROM_SAMPLES | BRF_SND        }, // 25 Samples
    { "mpr-20813.32", 0x200000, 0x1908679c, ROM_SAMPLES | BRF_SND        }, // 26
    { "mpr-20814.36", 0x200000, 0xe8ebc74c, ROM_SAMPLES | BRF_SND        }, // 27
    { "mpr-20815.37", 0x200000, 0x1b5aaae4, ROM_SAMPLES | BRF_SND        }, // 28
};

STD_ROM_PICK(dynamcopb)
STD_ROM_FN(dynamcopb)

static INT32 DynamcopbInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    prot_5881 = 0x2c2a4a93;
    return DrvInit();
}

struct BurnDriver BurnDrvDynamcopb = {
    "dynamcopb", "dynamcop", NULL, NULL, "1998",
    "Dynamite Cop (Export, Model 2B)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SCRFIGHT, 0,
    NULL, dynamcopbRomInfo, dynamcopbRomName, NULL, NULL, NULL, NULL, DynamcopInputInfo, Vf2DIPInfo,
    DynamcopbInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dynamite Deka 2 (Japan, Model 2B)

static struct BurnRomInfo dyndeka2bRomDesc[] = {
    { "epr-20936.15", 0x080000, 0x23ef98f2, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20937.16", 0x080000, 0x25a14e00, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-20934.13", 0x080000, 0x618a68bf, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-20935.14", 0x080000, 0x13abe49c, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20797.10", 0x400000, 0x87bab1e4, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-20798.11", 0x400000, 0x40dd752b, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20795.8",  0x400000, 0x0ef85e12, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-20796.9",  0x400000, 0x870139cb, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-20793.6",  0x400000, 0x42ea08f8, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-20794.7",  0x400000, 0x8e5cd1db, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-20791.4",  0x400000, 0x4883d0df, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-20792.5",  0x400000, 0x47becfa2, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-20799.16", 0x400000, 0x424571bf, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-20803.20", 0x400000, 0x61a8ad52, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-20800.17", 0x400000, 0x3c2ee808, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-20804.21", 0x400000, 0x03b35cb8, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-20801.18", 0x400000, 0xc6914173, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-20805.22", 0x400000, 0xf6605ede, ROM_POLY | BRF_GRA           }, // 17
    { "mpr-20802.19", 0x400000, 0xd11b5267, ROM_POLY | BRF_GRA           }, // 18
    { "mpr-20806.23", 0x400000, 0x0c942073, ROM_POLY | BRF_GRA           }, // 19
    { "mpr-20809.25", 0x400000, 0x3b7b4622, ROM_TEX | BRF_GRA            }, // 20 Textures
    { "mpr-20807.24", 0x400000, 0x1241e0f2, ROM_TEX | BRF_GRA            }, // 21
    { "mpr-20810.27", 0x400000, 0x838a10a7, ROM_TEX | BRF_GRA            }, // 22
    { "mpr-20808.26", 0x400000, 0x706bd495, ROM_TEX | BRF_GRA            }, // 23
    { "epr-20811.30", 0x080000, 0xa154b83e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 24 68K Code
    { "mpr-20812.31", 0x200000, 0x695b6088, ROM_SAMPLES | BRF_SND        }, // 25 Samples
    { "mpr-20813.32", 0x200000, 0x1908679c, ROM_SAMPLES | BRF_SND        }, // 26
    { "mpr-20814.36", 0x200000, 0xe8ebc74c, ROM_SAMPLES | BRF_SND        }, // 27
    { "mpr-20815.37", 0x200000, 0x1b5aaae4, ROM_SAMPLES | BRF_SND        }, // 28
};

STD_ROM_PICK(dyndeka2b)
STD_ROM_FN(dyndeka2b)

struct BurnDriver BurnDrvDyndeka2b = {
    "dyndeka2b", "dynamcop", NULL, NULL, "1998",
    "Dynamite Deka 2 (Japan, Model 2B)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SCRFIGHT, 0,
    NULL, dyndeka2bRomInfo, dyndeka2bRomName, NULL, NULL, NULL, NULL, DynamcopInputInfo, Vf2DIPInfo,
    DynamcopbInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dynamite Cop (USA, Model 2C)

static struct BurnRomInfo dynamcopcRomDesc[] = {
    { "epr-20952.15", 0x080000, 0xec8bc896, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20953.16", 0x080000, 0xa8276ffd, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-20950.13", 0x080000, 0x618a68bf, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-20951.14", 0x080000, 0x13abe49c, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20797.10", 0x400000, 0x87bab1e4, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-20798.11", 0x400000, 0x40dd752b, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20795.8",  0x400000, 0x0ef85e12, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-20796.9",  0x400000, 0x870139cb, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-20793.6",  0x400000, 0x42ea08f8, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-20794.7",  0x400000, 0x8e5cd1db, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-20791.4",  0x400000, 0x4883d0df, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-20792.5",  0x400000, 0x47becfa2, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-20799.16", 0x400000, 0x424571bf, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-20803.20", 0x400000, 0x61a8ad52, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-20800.17", 0x400000, 0x3c2ee808, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-20804.21", 0x400000, 0x03b35cb8, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-20801.18", 0x400000, 0xc6914173, ROM_POLY | BRF_GRA           }, // 16
    { "mpr-20805.22", 0x400000, 0xf6605ede, ROM_POLY | BRF_GRA           }, // 17
    { "mpr-20802.19", 0x400000, 0xd11b5267, ROM_POLY | BRF_GRA           }, // 18
    { "mpr-20806.23", 0x400000, 0x0c942073, ROM_POLY | BRF_GRA           }, // 19
    { "mpr-20809.25", 0x400000, 0x3b7b4622, ROM_TEX | BRF_GRA            }, // 20 Textures
    { "mpr-20807.24", 0x400000, 0x1241e0f2, ROM_TEX | BRF_GRA            }, // 21
    { "mpr-20810.27", 0x400000, 0x838a10a7, ROM_TEX | BRF_GRA            }, // 22
    { "mpr-20808.26", 0x400000, 0x706bd495, ROM_TEX | BRF_GRA            }, // 23
    { "epr-20811.30", 0x080000, 0xa154b83e, ROM_SCSP | BRF_PRG | BRF_ESS }, // 24 68K Code
    { "mpr-20812.31", 0x200000, 0x695b6088, ROM_SAMPLES | BRF_SND        }, // 25 Samples
    { "mpr-20813.32", 0x200000, 0x1908679c, ROM_SAMPLES | BRF_SND        }, // 26
    { "mpr-20814.36", 0x200000, 0xe8ebc74c, ROM_SAMPLES | BRF_SND        }, // 27
    { "mpr-20815.37", 0x200000, 0x1b5aaae4, ROM_SAMPLES | BRF_SND        }, // 28
};

STD_ROM_PICK(dynamcopc)
STD_ROM_FN(dynamcopc)

static INT32 DynamcopcInit()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 2;
    prot_5881 = 0x2c2a4a93;
    return DrvInit();
}

struct BurnDriver BurnDrvDynamcopc = {
    "dynamcopc", "dynamcop", NULL, NULL, "1998",
    "Dynamite Cop (USA, Model 2C)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_SCRFIGHT, 0,
    NULL, dynamcopcRomInfo, dynamcopcRomName, NULL, NULL, NULL, NULL, DynamcopInputInfo, Vf2DIPInfo,
    DynamcopcInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Pilot Kids (Model 2B, Revision A)

static struct BurnRomInfo pltkidsRomDesc[] = {
    { "epr-21285a.15", 0x080000, 0xbdde5b41, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-21286a.16", 0x080000, 0xc8092e0e, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-21262.da0", 0x400000, 0xaa71353e, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-21263.da1", 0x400000, 0xd55d4509, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-21264.tp0", 0x400000, 0x6b35204d, ROM_POLY | BRF_GRA           }, //  4 Polygons
    { "mpr-21268.tp1", 0x400000, 0x16ce2147, ROM_POLY | BRF_GRA           }, //  5
    { "mpr-21265.tp2", 0x400000, 0xf061e639, ROM_POLY | BRF_GRA           }, //  6
    { "mpr-21269.tp3", 0x400000, 0x8c06255e, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-21266.tp4", 0x400000, 0xf9c32021, ROM_POLY | BRF_GRA           }, //  8
    { "mpr-21270.tp5", 0x400000, 0xb61f81c3, ROM_POLY | BRF_GRA           }, //  9
    { "mpr-21267.tp6", 0x400000, 0xc42cc938, ROM_POLY | BRF_GRA           }, // 10
    { "mpr-21271.tp7", 0x400000, 0xa5325c75, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-21274.tx1", 0x400000, 0xf045e3d1, ROM_TEX | BRF_GRA            }, // 12 Textures
    { "mpr-21272.tx0", 0x400000, 0xdd605c21, ROM_TEX | BRF_GRA            }, // 13
    { "mpr-21275.tx3", 0x400000, 0xc4870b7c, ROM_TEX | BRF_GRA            }, // 14
    { "mpr-21273.tx2", 0x400000, 0x722ec8a2, ROM_TEX | BRF_GRA            }, // 15
    { "epr-21276.sd0", 0x080000, 0x8f415bc3, ROM_SCSP | BRF_PRG | BRF_ESS }, // 16 68K Code
    { "mpr-21277.sd1", 0x200000, 0xbfba0ff6, ROM_SAMPLES | BRF_SND        }, // 17 Samples
    { "mpr-21278.sd2", 0x200000, 0x27e18e08, ROM_SAMPLES | BRF_SND        }, // 18
    { "mpr-21279.sd3", 0x200000, 0x3a8dcf68, ROM_SAMPLES | BRF_SND        }, // 19
    { "mpr-21280.sd4", 0x200000, 0xaa548124, ROM_SAMPLES | BRF_SND        }, // 20
};

STD_ROM_PICK(pltkids)
STD_ROM_FN(pltkids)

static INT32 PltkidsInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    prot_5881 = 0x042e2dc1;
    return DrvInit();
}

struct BurnDriver BurnDrvPltkids = {
    "pltkids", NULL, NULL, NULL, "1998",
    "Pilot Kids (Model 2B, Revision A)\0", NULL, "Psikyo", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_VERSHOOT, 0,
    NULL, pltkidsRomInfo, pltkidsRomName, NULL, NULL, NULL, NULL, ZerogunInputInfo, PltkidsDIPInfo,
    PltkidsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Pilot Kids (Model 2A)

static struct BurnRomInfo pltkidsaRomDesc[] = {
    { "epr-21281.pr0", 0x080000, 0x293ead5d, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-21282.pr1", 0x080000, 0xed0e7b9e, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-21262.da0", 0x400000, 0xaa71353e, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-21263.da1", 0x400000, 0xd55d4509, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "mpr-21264.tp0", 0x400000, 0x6b35204d, ROM_POLY | BRF_GRA           }, //  4 Polygons
    { "mpr-21268.tp1", 0x400000, 0x16ce2147, ROM_POLY | BRF_GRA           }, //  5
    { "mpr-21265.tp2", 0x400000, 0xf061e639, ROM_POLY | BRF_GRA           }, //  6
    { "mpr-21269.tp3", 0x400000, 0x8c06255e, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-21266.tp4", 0x400000, 0xf9c32021, ROM_POLY | BRF_GRA           }, //  8
    { "mpr-21270.tp5", 0x400000, 0xb61f81c3, ROM_POLY | BRF_GRA           }, //  9
    { "mpr-21267.tp6", 0x400000, 0xc42cc938, ROM_POLY | BRF_GRA           }, // 10
    { "mpr-21271.tp7", 0x400000, 0xa5325c75, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-21274.tx1", 0x400000, 0xf045e3d1, ROM_TEX | BRF_GRA            }, // 12 Textures
    { "mpr-21272.tx0", 0x400000, 0xdd605c21, ROM_TEX | BRF_GRA            }, // 13
    { "mpr-21275.tx3", 0x400000, 0xc4870b7c, ROM_TEX | BRF_GRA            }, // 14
    { "mpr-21273.tx2", 0x400000, 0x722ec8a2, ROM_TEX | BRF_GRA            }, // 15
    { "epr-21276.sd0", 0x080000, 0x8f415bc3, ROM_SCSP | BRF_PRG | BRF_ESS }, // 16 68K Code
    { "mpr-21277.sd1", 0x200000, 0xbfba0ff6, ROM_SAMPLES | BRF_SND        }, // 17 Samples
    { "mpr-21278.sd2", 0x200000, 0x27e18e08, ROM_SAMPLES | BRF_SND        }, // 18
    { "mpr-21279.sd3", 0x200000, 0x3a8dcf68, ROM_SAMPLES | BRF_SND        }, // 19
    { "mpr-21280.sd4", 0x200000, 0xaa548124, ROM_SAMPLES | BRF_SND        }, // 20
    { "opr-14742a.45", 0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 21 TGP Tables
    { "opr-14743a.46", 0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 22
    { "opr-14744.58",  0x020000, 0x730ea9e0, BRF_OPT                      }, // 23 1/x table
    { "opr-14745.59",  0x020000, 0x4c934d96, BRF_OPT                      }, // 24
    { "opr-14746.62",  0x020000, 0x2a266cbd, BRF_OPT                      }, // 25 1/sqrt(x) table
    { "opr-14747.63",  0x020000, 0xa4ad5e19, BRF_OPT                      }, // 26
    { "mpr-16310.15",  0x080000, 0xc078a780, BRF_OPT                      }, // 27 Video board (unknown)
    { "mpr-16311.16",  0x080000, 0x452a492b, BRF_OPT                      }, // 28
    { "mpr-16312.14",  0x080000, 0xa25fef5b, BRF_OPT                      }, // 29
};

STD_ROM_PICK(pltkidsa)
STD_ROM_FN(pltkidsa)

static INT32 PltkidsaInit()
{
    board_2a = 1;
    data_mirror = 2;
    prot_5881 = 0x042e2dc1;
    return DrvInit();
}

struct BurnDriver BurnDrvPltkidsa = {
    "pltkidsa", "pltkids", NULL, NULL, "1998",
    "Pilot Kids (Model 2A)\0", NULL, "Psikyo", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING | BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_VERSHOOT, 0,
    NULL, pltkidsaRomInfo, pltkidsaRomName, NULL, NULL, NULL, NULL, ZerogunInputInfo, PltkidsDIPInfo,
    PltkidsaInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Hanguk Pro Yagu 98

static struct BurnRomInfo hpyagu98RomDesc[] = {
    { "hn27c4096.12",    0x080000, 0xbe721c2d, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "hn27c4096.13",    0x080000, 0xbd86a3f9, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "hn27c4096.14",    0x080000, 0x01867b65, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "hn27c4096.15",    0x080000, 0xe8d43bdc, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "bb-dt-0.10",      0x400000, 0xf3c7a573, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "bb-dt-1.11",      0x400000, 0xdc755bf8, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "bb-dt-2.8",       0x400000, 0x0eb6f7f8, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "bb-dt-3.9",       0x400000, 0x40d78440, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "bb-dt-4.6",       0x400000, 0xc02187d9, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "bb-dt-5.7",       0x400000, 0x546b61cd, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "bb-dt-6.4",       0x400000, 0x2107281c, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "bb-dt-7.5",       0x400000, 0x05f1b8e7, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "bb-tp-0.16",      0x400000, 0x562f98b3, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "bb-tp-1.20",      0x400000, 0xe731bdb4, ROM_POLY | BRF_GRA           }, // 13
    { "bb-tp-2.17",      0x400000, 0x095c0357, ROM_POLY | BRF_GRA           }, // 14
    { "bb-tp-3.21",      0x400000, 0xdbadc020, ROM_POLY | BRF_GRA           }, // 15
    { "bb-tx-1.25",      0x400000, 0xac04ce3c, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "bb-tx-0.24",      0x400000, 0xd241a138, ROM_TEX | BRF_GRA            }, // 17
    { "am27c1024.30",    0x020000, 0x023c64f1, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "bb-sn-1.31",      0x200000, 0x83b5f404, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "bb-sn-2.32",      0x200000, 0xdcf9ffd9, ROM_SAMPLES | BRF_SND        }, // 20
    { "bb-sn-3.36",      0x200000, 0xe4c938b2, ROM_SAMPLES | BRF_SND        }, // 21
    { "bb-sn-4.37",      0x200000, 0x8692fbf3, ROM_SAMPLES | BRF_SND        }, // 22
    { "hpyagu98_nvram",  0x000080, 0x3634c60f, ROM_EEPROM | BRF_OPT         }, // 23 EEPROM
    { "hpyagu98_backup", 0x004000, 0x979751d5, ROM_BACKUP | BRF_OPT         }, // 24 Backup RAM
    { "opr-14742a.45",   0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 25 TGP Tables
    { "opr-14743a.46",   0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 26
    { "opr-14744.58",    0x020000, 0x730ea9e0, BRF_OPT                      }, // 27 1/x table
    { "opr-14745.59",    0x020000, 0x4c934d96, BRF_OPT                      }, // 28
    { "opr-14746.62",    0x020000, 0x2a266cbd, BRF_OPT                      }, // 29 1/sqrt(x) table
    { "opr-14747.63",    0x020000, 0xa4ad5e19, BRF_OPT                      }, // 30
    { "mpr-16310.15",    0x080000, 0xc078a780, BRF_OPT                      }, // 31 Video board (unknown)
    { "mpr-16311.16",    0x080000, 0x452a492b, BRF_OPT                      }, // 32
    { "mpr-16312.14",    0x080000, 0xa25fef5b, BRF_OPT                      }, // 33
};

STD_ROM_PICK(hpyagu98)
STD_ROM_FN(hpyagu98)

static INT32 Hpyagu98Init()
{
    board_2a = 1;
    data_mirror = 2;
    tex_fill = 0xff;
    return DrvInit();
}

struct BurnDriver BurnDrvHpyagu98 = {
    "hpyagu98", NULL, NULL, NULL, "1998",
    "Hanguk Pro Yagu 98\0", NULL, "Deniam", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, hpyagu98RomInfo, hpyagu98RomName, NULL, NULL, NULL, NULL, Vf2InputInfo, Vf2DIPInfo,
    Hpyagu98Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Air Walkers

static struct BurnRomInfo airwlkrsRomDesc[] = {
    { "j_2-14_ic12_fe7e.12", 0x080000, 0x8851a8d7, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "j_2-14_ic13_d539.13", 0x080000, 0x72287ee0, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "mpr-19236.10",        0x400000, 0x3c26e978, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "mpr-19237.11",        0x400000, 0x961328b1, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "11-7_ic8_d400.8",     0x080000, 0x37f300bd, ROM_DATA | BRF_PRG | BRF_ESS }, //  4
    { "11-7_ic9_6e4a.9",     0x080000, 0x454e4a09, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19235.16",        0x200000, 0xeaad8f92, ROM_POLY | BRF_GRA           }, //  6 Polygons
    { "mpr-19232.20",        0x200000, 0xfd153001, ROM_POLY | BRF_GRA           }, //  7
    { "mpr-19234.25",        0x200000, 0xd7d69493, ROM_TEX | BRF_GRA            }, //  8 Textures
    { "mpr-19233.24",        0x200000, 0x7a2e51f1, ROM_TEX | BRF_GRA            }, //  9
    { "10-18_ic30_30f2.30",  0x080000, 0xde335a79, ROM_SCSP | BRF_PRG | BRF_ESS }, // 10 68K Code
    { "mpr-19243.31",        0x200000, 0x10f530c0, ROM_SAMPLES | BRF_SND        }, // 11 Samples
    { "mpr-19242.32",        0x200000, 0xc0772a28, ROM_SAMPLES | BRF_SND        }, // 12
    { "mpr-19241.36",        0x200000, 0x226fa430, ROM_SAMPLES | BRF_SND        }, // 13
    { "mpr-19240.37",        0x200000, 0xfb6edae7, ROM_SAMPLES | BRF_SND        }, // 14
    { "opr-14742a.45",       0x020000, 0x90c6b117, ROM_TGP | BRF_PRG | BRF_ESS  }, // 15 TGP Tables
    { "opr-14743a.46",       0x020000, 0xae7f446b, ROM_TGP | BRF_PRG | BRF_ESS  }, // 16
    { "opr-14744.58",        0x020000, 0x730ea9e0, BRF_OPT                      }, // 17 1/x table
    { "opr-14745.59",        0x020000, 0x4c934d96, BRF_OPT                      }, // 18
    { "opr-14746.62",        0x020000, 0x2a266cbd, BRF_OPT                      }, // 19 1/sqrt(x) table
    { "opr-14747.63",        0x020000, 0xa4ad5e19, BRF_OPT                      }, // 20
    { "mpr-16310.15",        0x080000, 0xc078a780, BRF_OPT                      }, // 21 Video board (unknown)
    { "mpr-16311.16",        0x080000, 0x452a492b, BRF_OPT                      }, // 22
    { "mpr-16312.14",        0x080000, 0xa25fef5b, BRF_OPT                      }, // 23
};

STD_ROM_PICK(airwlkrs)
STD_ROM_FN(airwlkrs)

static INT32 AirwlkrsInit()
{
    board_2a = 1;
    airwlkrs_game = 1;
    data_mirror = 1;
    tex_fill = 0xff;
    return DrvInit();
}

struct BurnDriver BurnDrvAirwlkrs = {
    "airwlkrs", NULL, NULL, NULL, "1997",
    "Air Walkers\0", NULL, "Data East Corporation", "Model 2A",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 4, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, airwlkrsRomInfo, airwlkrsRomName, NULL, NULL, NULL, NULL, AirwlkrsInputInfo, AirwlkrsDIPInfo,
    AirwlkrsInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Dynamite Baseball 97 (Revision A)

static struct BurnRomInfo dynabb97RomDesc[] = {
    { "epr-19833a.15", 0x080000, 0xd99ed1b2, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19834a.16", 0x080000, 0x24192bb1, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-19831a.13", 0x080000, 0x0527ea40, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-19832a.14", 0x080000, 0x2f380a40, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-19841.11",  0x400000, 0x989309af, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-19842.12",  0x400000, 0xeec54070, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-19839.9",   0x400000, 0xd5a74cf4, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-19840.10",  0x400000, 0x45704e95, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-19837.7",   0x400000, 0xc02187d9, ROM_DATA | BRF_PRG | BRF_ESS }, //  8
    { "mpr-19838.8",   0x400000, 0x546b61cd, ROM_DATA | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19835.5",   0x400000, 0xa3b0a37c, ROM_DATA | BRF_PRG | BRF_ESS }, // 10
    { "mpr-19836.6",   0x400000, 0xd70a32aa, ROM_DATA | BRF_PRG | BRF_ESS }, // 11
    { "mpr-19843.17",  0x400000, 0x019bc583, ROM_POLY | BRF_GRA           }, // 12 Polygons
    { "mpr-19845.21",  0x400000, 0x2d23e73a, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-19844.18",  0x400000, 0x150198d6, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-19846.22",  0x400000, 0xfe53cd17, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-19848.27",  0x400000, 0x4c0526b7, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-19847.25",  0x400000, 0xfe55edbd, ROM_TEX | BRF_GRA            }, // 17
    { "epr-19849.31",  0x080000, 0xb0d5bff0, ROM_SCSP | BRF_PRG | BRF_ESS }, // 18 68K Code
    { "mpr-19850.32",  0x200000, 0xe1fd27bf, ROM_SAMPLES | BRF_SND        }, // 19 Samples
    { "mpr-19851.33",  0x200000, 0xdc644077, ROM_SAMPLES | BRF_SND        }, // 20
    { "mpr-19852.34",  0x200000, 0xcfda4efd, ROM_SAMPLES | BRF_SND        }, // 21
    { "mpr-19853.35",  0x200000, 0xcfc64857, ROM_SAMPLES | BRF_SND        }, // 22
};

STD_ROM_PICK(dynabb97)
STD_ROM_FN(dynabb97)

struct BurnDriver BurnDrvDynabb97 = {
    "dynabb97", NULL, NULL, NULL, "1997",
    "Dynamite Baseball 97 (Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, dynabb97RomInfo, dynabb97RomName, NULL, NULL, NULL, NULL, DynabbInputInfo, Vf2DIPInfo,
    DynabbInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Wave Runner (Revision A)

static struct BurnRomInfo waverunrRomDesc[] = {
    { "epr-19282a.15", 0x080000, 0x5df58604, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19283a.16", 0x080000, 0xbca188e1, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-19291.11",  0x400000, 0x54431d67, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-19292.12",  0x400000, 0x9152d979, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19293.9",   0x400000, 0xb168bea9, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-19294.10",  0x400000, 0xc731e659, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "epr-19278.7",   0x080000, 0x29ed421d, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "epr-19279.8",   0x080000, 0x6ae9f899, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-19280.29",  0x080000, 0xc6b59fb9, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "epr-19281.30",  0x080000, 0x5a6110e7, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19287.17",  0x400000, 0x203b9e45, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-19288.21",  0x400000, 0x4a488e4d, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-19289.18",  0x400000, 0x35361cb3, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-19290.22",  0x400000, 0x67300826, ROM_POLY | BRF_GRA            }, // 13
    { "epr-19304.19",  0x080000, 0x1a7d9521, ROM_POLY | BRF_GRA            }, // 14
    { "epr-19305.23",  0x080000, 0x00412412, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-19286.27",  0x400000, 0x3ccc33cb, ROM_TEX | BRF_GRA             }, // 16 Textures
    { "mpr-19285.25",  0x400000, 0xa070fbd0, ROM_TEX | BRF_GRA             }, // 17
    { "epr-19303.28",  0x080000, 0xfcffc8a0, ROM_TEX | BRF_GRA             }, // 18
    { "epr-19302.26",  0x080000, 0xbd00933a, ROM_TEX | BRF_GRA             }, // 19
    { "epr-19284.31",  0x040000, 0xefe5f0f3, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 20 68K Code
    { "mpr-19295.32",  0x400000, 0xb14eeb09, ROM_SAMPLES | BRF_SND         }, // 21 Samples
    { "mpr-19296.34",  0x400000, 0xb4b9faff, ROM_SAMPLES | BRF_SND         }, // 22
};

STD_ROM_PICK(waverunr)
STD_ROM_FN(waverunr)

static INT32 WaverunrInit()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 1;
    analog_layout = AN_WAVERUNR;
    poly_mirror = 0x100000;
    tex_size_hi = 0x100000;
    return DrvInit();
}

struct BurnDriver BurnDrvWaverunr = {
    "waverunr", NULL, NULL, NULL, "1996",
    "Wave Runner (Revision A)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, waverunrRomInfo, waverunrRomName, NULL, NULL, NULL, NULL, WaverunrInputInfo, WaverunrDIPInfo,
    WaverunrInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Ski Super G

static struct BurnRomInfo skisuprgRomDesc[] = {
    { "epr-19489.15", 0x080000, 0x1df948a7, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19490.16", 0x080000, 0xe6fc24d3, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-19551.13", 0x080000, 0x3ee8f0d5, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-19552.14", 0x080000, 0xbaa2e49a, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19494.11", 0x400000, 0xf19cdb5c, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-19495.12", 0x400000, 0xd42e5ef2, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-19492.9",  0x400000, 0x4805318f, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-19493.10", 0x400000, 0x39daa909, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-19502.29", 0x400000, 0x2212d8d6, ROM_COPRO | BRF_PRG | BRF_ESS }, //  8 Copro Data
    { "mpr-19503.30", 0x400000, 0x3c9cfc73, ROM_COPRO | BRF_PRG | BRF_ESS }, //  9
    { "mpr-19496.17", 0x400000, 0x0e9aef4e, ROM_POLY | BRF_GRA            }, // 10 Polygons
    { "mpr-19497.21", 0x400000, 0x5397efe9, ROM_POLY | BRF_GRA            }, // 11
    { "mpr-19498.18", 0x400000, 0x32e5ae60, ROM_POLY | BRF_GRA            }, // 12
    { "mpr-19499.22", 0x400000, 0x2b9f5b48, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-19501.27", 0x400000, 0x66d7b02e, ROM_TEX | BRF_GRA             }, // 14 Textures
    { "mpr-19500.25", 0x400000, 0x905f5798, ROM_TEX | BRF_GRA             }, // 15
    { "epr-19491.31", 0x080000, 0x1c9b15fd, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 16 68K Code
    { "mpr-19504.32", 0x400000, 0x9419ec08, ROM_SAMPLES | BRF_SND         }, // 17 Samples
    { "mpr-19505.34", 0x400000, 0xeba7f41d, ROM_SAMPLES | BRF_SND         }, // 18
};

STD_ROM_PICK(skisuprg)
STD_ROM_FN(skisuprg)

static INT32 SkisuprgInit()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 2;
    analog_layout = AN_SKISUPRG;
    ski_board = 1;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriver BurnDrvSkisuprg = {
    "skisuprg", NULL, NULL, NULL, "1996",
    "Sega Ski Super G\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, skisuprgRomInfo, skisuprgRomName, NULL, NULL, NULL, NULL, SkisuprgInputInfo, SkisuprgDIPInfo,
    SkisuprgInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Sega Water Ski (Japan, Revision A)

static struct BurnRomInfo segawskiRomDesc[] = {
    { "epr-19963a.15", 0x080000, 0x89c9cb0d, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-19964a.16", 0x080000, 0xc382cefe, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "mpr-19980.11",  0x400000, 0x709804f2, ROM_DATA | BRF_PRG | BRF_ESS  }, //  2 Main Data
    { "mpr-19981.12",  0x400000, 0xa1e8ec09, ROM_DATA | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-19982.9",   0x400000, 0x41c398bb, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4
    { "mpr-19983.10",  0x400000, 0xe210dea2, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-19984.7",   0x400000, 0x14b967d1, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-19985.8",   0x400000, 0x57827677, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "epr-19961.5",   0x080000, 0xcc34ecaf, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "epr-19962.6",   0x080000, 0xe8a30e5e, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9
    { "mpr-19986.29",  0x400000, 0x4b8e26f8, ROM_COPRO | BRF_PRG | BRF_ESS }, // 10 Copro Data
    { "mpr-19987.30",  0x400000, 0x8d5b9d38, ROM_COPRO | BRF_PRG | BRF_ESS }, // 11
    { "mpr-19972.17",  0x400000, 0x493c0f8f, ROM_POLY | BRF_GRA            }, // 12 Polygons
    { "mpr-19973.21",  0x400000, 0x01b6f8e1, ROM_POLY | BRF_GRA            }, // 13
    { "mpr-19974.18",  0x400000, 0x2bd947d3, ROM_POLY | BRF_GRA            }, // 14
    { "mpr-19975.22",  0x400000, 0x07e6b699, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-19976.19",  0x400000, 0xf9496566, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-19977.23",  0x400000, 0xb3dbf54b, ROM_POLY | BRF_GRA            }, // 17
    { "mpr-19978.20",  0x400000, 0xc80f4ed7, ROM_POLY | BRF_GRA            }, // 18
    { "mpr-19979.24",  0x400000, 0x1c0db4d2, ROM_POLY | BRF_GRA            }, // 19
    { "mpr-19969.27",  0x400000, 0xc0c33d39, ROM_TEX | BRF_GRA             }, // 20 Textures
    { "mpr-19968.25",  0x400000, 0xb8d2f04f, ROM_TEX | BRF_GRA             }, // 21
    { "mpr-19971.28",  0x400000, 0xc8708096, ROM_TEX | BRF_GRA             }, // 22
    { "mpr-19970.26",  0x400000, 0xc59d8d36, ROM_TEX | BRF_GRA             }, // 23
    { "epr-19967.31",  0x080000, 0xc6b8ef3f, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 24 68K Code
    { "mpr-19988.32",  0x400000, 0x303732fb, ROM_SAMPLES | BRF_SND         }, // 25 Samples
    { "mpr-19989.34",  0x400000, 0x8074a4b3, ROM_SAMPLES | BRF_SND         }, // 26
};

STD_ROM_PICK(segawski)
STD_ROM_FN(segawski)

static INT32 SegawskiInit()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 1;
    analog_layout = AN_SEGAWSKI;
    return DrvInit();
}

struct BurnDriver BurnDrvSegawski = {
    "segawski", NULL, NULL, NULL, "1997",
    "Sega Water Ski (Japan, Revision A)\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 1, HARDWARE_SEGA_MISC, GBF_SPORTSMISC, 0,
    NULL, segawskiRomInfo, segawskiRomName, NULL, NULL, NULL, NULL, SegawskiInputInfo, WaverunrDIPInfo,
    SegawskiInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Behind Enemy Lines

static struct BurnRomInfo belRomDesc[] = {
    { "epr-20225.15", 0x020000, 0x4abc6b59, ROM_I960 | BRF_PRG | BRF_ESS  }, //  0 i960 Code
    { "epr-20226.16", 0x020000, 0x43e05b3a, ROM_I960 | BRF_PRG | BRF_ESS  }, //  1
    { "epr-20223.13", 0x020000, 0x61b1be98, ROM_I960 | BRF_PRG | BRF_ESS  }, //  2
    { "epr-20224.14", 0x020000, 0xeb2d7dbf, ROM_I960 | BRF_PRG | BRF_ESS  }, //  3
    { "mpr-20233.11", 0x200000, 0x3e079a3b, ROM_DATA | BRF_PRG | BRF_ESS  }, //  4 Main Data
    { "mpr-20234.12", 0x200000, 0x58bde826, ROM_DATA | BRF_PRG | BRF_ESS  }, //  5
    { "mpr-20231.9",  0x200000, 0xb3393e93, ROM_DATA | BRF_PRG | BRF_ESS  }, //  6
    { "mpr-20232.10", 0x200000, 0xda4a2e11, ROM_DATA | BRF_PRG | BRF_ESS  }, //  7
    { "mpr-20229.7",  0x200000, 0xcdec7bf4, ROM_DATA | BRF_PRG | BRF_ESS  }, //  8
    { "mpr-20230.8",  0x200000, 0xa166fa87, ROM_DATA | BRF_PRG | BRF_ESS  }, //  9
    { "mpr-20227.5",  0x200000, 0x1277686e, ROM_DATA | BRF_PRG | BRF_ESS  }, // 10
    { "mpr-20228.6",  0x200000, 0x49cb5568, ROM_DATA | BRF_PRG | BRF_ESS  }, // 11
    { "mpr-20236.29", 0x200000, 0x8de9a3c2, ROM_COPRO | BRF_PRG | BRF_ESS }, // 12 Copro Data
    { "mpr-20235.30", 0x200000, 0x78fa11ef, ROM_COPRO | BRF_PRG | BRF_ESS }, // 13
    { "mpr-20244.17", 0x200000, 0x9d2a8660, ROM_POLY | BRF_GRA            }, // 14 Polygons
    { "mpr-20240.21", 0x200000, 0x51615908, ROM_POLY | BRF_GRA            }, // 15
    { "mpr-20243.18", 0x200000, 0x48671f7c, ROM_POLY | BRF_GRA            }, // 16
    { "mpr-20239.22", 0x200000, 0x6cd8d8a5, ROM_POLY | BRF_GRA            }, // 17
    { "mpr-20242.19", 0x200000, 0xe7f86ac7, ROM_POLY | BRF_GRA            }, // 18
    { "mpr-20238.23", 0x200000, 0x0a480c7c, ROM_POLY | BRF_GRA            }, // 19
    { "mpr-20241.20", 0x200000, 0x51974b98, ROM_POLY | BRF_GRA            }, // 20
    { "mpr-20237.24", 0x200000, 0x89b5d8b6, ROM_POLY | BRF_GRA            }, // 21
    { "mpr-20247.27", 0x200000, 0x00b0417d, ROM_TEX | BRF_GRA             }, // 22 Textures
    { "mpr-20245.25", 0x200000, 0x36490a08, ROM_TEX | BRF_GRA             }, // 23
    { "mpr-20248.28", 0x200000, 0x0ace6bef, ROM_TEX | BRF_GRA             }, // 24
    { "mpr-20246.26", 0x200000, 0x250d6ca1, ROM_TEX | BRF_GRA             }, // 25
    { "mpr-20249.31", 0x020000, 0xdc24f13d, ROM_SCSP | BRF_PRG | BRF_ESS  }, // 26 68K Code
    { "mpr-20250.32", 0x200000, 0x91b735d3, ROM_SAMPLES | BRF_SND         }, // 27 Samples
    { "mpr-20251.33", 0x200000, 0x703a947b, ROM_SAMPLES | BRF_SND         }, // 28
    { "mpr-20252.34", 0x200000, 0x8f48f375, ROM_SAMPLES | BRF_SND         }, // 29
    { "mpr-20253.35", 0x200000, 0xca6aa17c, ROM_SAMPLES | BRF_SND         }, // 30
};

STD_ROM_PICK(bel)
STD_ROM_FN(bel)

static INT32 BelInit()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 2;
    gun_game = 3;
    gun_bel = 1;
    eeprom_settings = bel_eeprom;
    tex_size = 0x400000;
    tex_size_hi = 0x400000;
    return DrvInit();
}

struct BurnDriver BurnDrvBel = {
    "bel", NULL, NULL, NULL, "1997",
    "Behind Enemy Lines\0", NULL, "Sega / EPL Productions", "Model 2C",
    NULL, NULL, NULL, NULL,
    BDF_GAME_WORKING, 2, HARDWARE_SEGA_MISC, GBF_SHOOT, 0,
    NULL, belRomInfo, belRomName, NULL, NULL, NULL, NULL, BelInputInfo, Vcop2DIPInfo,
    BelInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Royal Ascot II

static struct BurnRomInfo rascot2RomDesc[] = {
    { "epr-20166.15", 0x020000, 0x520479a4, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-20167.16", 0x020000, 0xe92f3d55, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "epr-20164.13", 0x020000, 0x576a15dc, ROM_I960 | BRF_PRG | BRF_ESS }, //  2
    { "epr-20165.14", 0x020000, 0x7527f33b, ROM_I960 | BRF_PRG | BRF_ESS }, //  3
    { "mpr-20171.11", 0x400000, 0x9f2327c6, ROM_DATA | BRF_PRG | BRF_ESS }, //  4 Main Data
    { "mpr-20172.12", 0x400000, 0x40b4f8e6, ROM_DATA | BRF_PRG | BRF_ESS }, //  5
    { "mpr-20169.9",  0x400000, 0xb5be4d6b, ROM_DATA | BRF_PRG | BRF_ESS }, //  6
    { "mpr-20170.10", 0x400000, 0x7b05cf33, ROM_DATA | BRF_PRG | BRF_ESS }, //  7
    { "mpr-20173.17", 0x400000, 0x60bd684e, ROM_POLY | BRF_GRA           }, //  8 Polygons
    { "mpr-20177.21", 0x400000, 0x4ba5199d, ROM_POLY | BRF_GRA           }, //  9
    { "mpr-20174.18", 0x400000, 0x6751ada5, ROM_POLY | BRF_GRA           }, // 10
    { "mpr-20178.22", 0x400000, 0xf4fa00aa, ROM_POLY | BRF_GRA           }, // 11
    { "mpr-20175.19", 0x400000, 0x801f4eff, ROM_POLY | BRF_GRA           }, // 12
    { "mpr-20179.23", 0x400000, 0xbd2c4e65, ROM_POLY | BRF_GRA           }, // 13
    { "mpr-20176.20", 0x400000, 0x50cb6b5a, ROM_POLY | BRF_GRA           }, // 14
    { "mpr-20180.24", 0x400000, 0xdf16f2ca, ROM_POLY | BRF_GRA           }, // 15
    { "mpr-20183.27", 0x400000, 0x48520d72, ROM_TEX | BRF_GRA            }, // 16 Textures
    { "mpr-20181.25", 0x400000, 0x99bfa480, ROM_TEX | BRF_GRA            }, // 17
    { "mpr-20184.28", 0x400000, 0xb8df0b12, ROM_TEX | BRF_GRA            }, // 18
    { "mpr-20182.26", 0x400000, 0xe3f085fe, ROM_TEX | BRF_GRA            }, // 19
    { "epr-20168.31", 0x020000, 0x13a6a78d, ROM_SCSP | BRF_PRG | BRF_ESS }, // 20 68K Code
    { "epr-20185.32", 0x200000, 0x168cc361, ROM_SAMPLES | BRF_SND        }, // 21 Samples
};

STD_ROM_PICK(rascot2)
STD_ROM_FN(rascot2)

static INT32 Rascot2Init()
{
    board_2a = 1;
    board_2c = 1;
    data_mirror = 2;
    return DrvInit();
}

struct BurnDriverD BurnDrvRascot2 = {
    "rascot2", NULL, NULL, NULL, "1997",
    "Royal Ascot II\0", NULL, "Sega", "Model 2C",
    NULL, NULL, NULL, NULL,
    0, 2, HARDWARE_SEGA_MISC, GBF_CASINO, 0,
    NULL, rascot2RomInfo, rascot2RomName, NULL, NULL, NULL, NULL, ZerogunInputInfo, PltkidsDIPInfo,
    Rascot2Init, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Power Sled (Slave, Revision A)

static struct BurnRomInfo powsledRomDesc[] = {
    { "epr-19470a.15", 0x080000, 0x8f28cc09, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19471a.16", 0x080000, 0x01a013e3, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "fpr-19468.11",  0x400000, 0x56fae4e2, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "fpr-19469.12",  0x400000, 0x5579c922, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "fpr-19455.17",  0x400000, 0x165ee345, ROM_POLY | BRF_GRA           }, //  4 Polygons
    { "fpr-19456.21",  0x400000, 0xc3b2e2c5, ROM_POLY | BRF_GRA           }, //  5
    { "fpr-19458.27",  0x400000, 0xf24acca2, ROM_TEX | BRF_GRA            }, //  6 Textures
    { "fpr-19457.25",  0x400000, 0x79d7e6fa, ROM_TEX | BRF_GRA            }, //  7
    { "epr-19466.31",  0x020000, 0xc42892a5, ROM_SCSP | BRF_PRG | BRF_ESS }, //  8 68K Code
    { "fpr-19459.32",  0x400000, 0xa424743f, ROM_SAMPLES | BRF_SND        }, //  9 Samples
};

STD_ROM_PICK(powsled)
STD_ROM_FN(powsled)

static INT32 PowsledInit()
{
    board_2a = 1;
    board_2b = 1;
    data_mirror = 2;
    analog_layout = AN_POWSLED;
    tex_size = 0x800000;
    return DrvInit();
}

struct BurnDriverD BurnDrvPowsled = {
    "powsled", NULL, NULL, NULL, "1996",
    "Power Sled (Slave, Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    0, 2, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, powsledRomInfo, powsledRomName, NULL, NULL, NULL, NULL, PowsledInputInfo, VonDIPInfo,
    PowsledInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Power Sled (Relay, Revision A)

static struct BurnRomInfo powsledrRomDesc[] = {
    { "epr-19472a.15", 0x080000, 0x7a947eb7, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19473a.16", 0x080000, 0x165d77ae, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "fpr-19468.11",  0x400000, 0x56fae4e2, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "fpr-19469.12",  0x400000, 0x5579c922, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "fpr-19455.17",  0x400000, 0x165ee345, ROM_POLY | BRF_GRA           }, //  4 Polygons
    { "fpr-19456.21",  0x400000, 0xc3b2e2c5, ROM_POLY | BRF_GRA           }, //  5
    { "fpr-19458.27",  0x400000, 0xf24acca2, ROM_TEX | BRF_GRA            }, //  6 Textures
    { "fpr-19457.25",  0x400000, 0x79d7e6fa, ROM_TEX | BRF_GRA            }, //  7
    { "epr-19467.31",  0x020000, 0x5e8b9763, ROM_SCSP | BRF_PRG | BRF_ESS }, //  8 68K Code
    { "fpr-19460.32",  0x400000, 0x456967cc, ROM_SAMPLES | BRF_SND        }, //  9 Samples
    { "fpr-19461.34",  0x400000, 0x7b91d65b, ROM_SAMPLES | BRF_SND        }, // 10
};

STD_ROM_PICK(powsledr)
STD_ROM_FN(powsledr)

struct BurnDriverD BurnDrvPowsledr = {
    "powsledr", "powsled", NULL, NULL, "1996",
    "Power Sled (Relay, Revision A)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_CLONE, 2, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, powsledrRomInfo, powsledrRomName, NULL, NULL, NULL, NULL, PowsledInputInfo, VonDIPInfo,
    PowsledInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};


// Power Sled (Main, hack of Relay)

static struct BurnRomInfo powsledmRomDesc[] = {
    { "epr-19472a.15", 0x080000, 0x7a947eb7, ROM_I960 | BRF_PRG | BRF_ESS }, //  0 i960 Code
    { "epr-19473a.16", 0x080000, 0x165d77ae, ROM_I960 | BRF_PRG | BRF_ESS }, //  1
    { "fpr-19468.11",  0x400000, 0x56fae4e2, ROM_DATA | BRF_PRG | BRF_ESS }, //  2 Main Data
    { "fpr-19469.12",  0x400000, 0x5579c922, ROM_DATA | BRF_PRG | BRF_ESS }, //  3
    { "fpr-19455.17",  0x400000, 0x165ee345, ROM_POLY | BRF_GRA           }, //  4 Polygons
    { "fpr-19456.21",  0x400000, 0xc3b2e2c5, ROM_POLY | BRF_GRA           }, //  5
    { "fpr-19458.27",  0x400000, 0xf24acca2, ROM_TEX | BRF_GRA            }, //  6 Textures
    { "fpr-19457.25",  0x400000, 0x79d7e6fa, ROM_TEX | BRF_GRA            }, //  7
    { "epr-19467.31",  0x020000, 0x5e8b9763, ROM_SCSP | BRF_PRG | BRF_ESS }, //  8 68K Code
    { "fpr-19460.32",  0x400000, 0x456967cc, ROM_SAMPLES | BRF_SND        }, //  9 Samples
    { "fpr-19461.34",  0x400000, 0x7b91d65b, ROM_SAMPLES | BRF_SND        }, // 10
};

STD_ROM_PICK(powsledm)
STD_ROM_FN(powsledm)

static INT32 PowsledmInit()
{
    powsled_main = 1;
    return PowsledInit();
}

struct BurnDriverD BurnDrvPowsledm = {
    "powsledm", "powsled", NULL, NULL, "1996",
    "Power Sled (Main, hack of Relay)\0", NULL, "Sega", "Model 2B",
    NULL, NULL, NULL, NULL,
    BDF_CLONE | BDF_HACK, 2, HARDWARE_SEGA_MISC, GBF_RACING, 0,
    NULL, powsledmRomInfo, powsledmRomName, NULL, NULL, NULL, NULL, PowsledInputInfo, VonDIPInfo,
    PowsledmInit, DrvExit, DrvFrame, DrvDraw, DrvScan, &DrvRecalc, 0x2000,
    496, 384, 4, 3
};
