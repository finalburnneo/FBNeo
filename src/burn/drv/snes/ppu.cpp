
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "ppu.h"
#include "snes.h"
#include "statehandler.h"

// array for layer definitions per mode:
//   0-7: mode 0-7; 8: mode 1 + l3prio; 9: mode 7 + extbg

//   0-3; layers 1-4; 4: sprites; 5: nonexistent
static const int layersPerMode[10][12] = {
  {4, 0, 1, 4, 0, 1, 4, 2, 3, 4, 2, 3},
  {4, 0, 1, 4, 0, 1, 4, 2, 4, 2, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5},
  {4, 0, 4, 4, 0, 4, 5, 5, 5, 5, 5, 5},
  {4, 4, 4, 0, 4, 5, 5, 5, 5, 5, 5, 5},
  {2, 4, 0, 1, 4, 0, 1, 4, 4, 2, 5, 5},
  {4, 4, 1, 4, 0, 4, 1, 5, 5, 5, 5, 5}
};

static const int prioritysPerMode[10][12] = {
  {3, 1, 1, 2, 0, 0, 1, 1, 1, 0, 0, 0},
  {3, 1, 1, 2, 0, 0, 1, 1, 0, 0, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5},
  {3, 1, 2, 1, 0, 0, 5, 5, 5, 5, 5, 5},
  {3, 2, 1, 0, 0, 5, 5, 5, 5, 5, 5, 5},
  {1, 3, 1, 1, 2, 0, 0, 1, 0, 0, 5, 5},
  {3, 2, 1, 1, 0, 0, 0, 5, 5, 5, 5, 5}
};

static const int layerCountPerMode[10] = {
  12, 10, 8, 8, 8, 8, 6, 5, 10, 7
};

static const int bitDepthsPerMode[10][4] = {
  {2, 2, 2, 2},
  {4, 4, 2, 5},
  {4, 4, 5, 5},
  {8, 4, 5, 5},
  {8, 2, 5, 5},
  {4, 2, 5, 5},
  {4, 5, 5, 5},
  {8, 5, 5, 5},
  {4, 4, 2, 5},
  {8, 7, 5, 5}
};

static const int spriteSizes[8][2] = {
  {8, 16}, {8, 32}, {8, 64}, {16, 32},
  {16, 64}, {32, 64}, {16, 32}, {16, 32}
};

static uint32_t bright_lut[0x10];
static uint8_t color_clamp_lut[0x20 * 3];
static uint8_t *color_clamp_lut_i20 = &color_clamp_lut[0x20];


static Snes* snes;
// vram access
static uint16_t vram[0x8000];
static uint16_t vramPointer;
static bool vramIncrementOnHigh;
static uint16_t vramIncrement;
static uint8_t vramRemapMode;
static uint16_t vramReadBuffer;
// cgram access
static uint16_t cgram[0x100];
static uint8_t cgramPointer;
static bool cgramSecondWrite;
static uint8_t cgramBuffer;
// oam access
static uint16_t oam[0x100];
static uint8_t highOam[0x20];
static uint8_t oamAdr;
static uint8_t oamAdrWritten;
static bool oamInHigh;
static bool oamInHighWritten;
static bool oamSecondWrite;
static uint8_t oamBuffer;
// object/sprites
static bool objPriority;
static uint16_t objTileAdr1;
static uint16_t objTileAdr2;
static uint8_t objSize;
static uint8_t objPixelBuffer[256]; // line buffers
static uint8_t objPriorityBuffer[256];
static bool timeOver;
static bool rangeOver;
static bool objInterlace;
// background layers
static BgLayer bgLayer[4];
static uint8_t scrollPrev;
static uint8_t scrollPrev2;
static uint8_t mosaicSize;
static uint8_t mosaicStartLine;
// layers
static Layer layer[5];
// mode 7
static int16_t m7matrix[8]; // a, b, c, d, x, y, h, v
static uint8_t m7prev;
static bool m7largeField;
static bool m7charFill;
static bool m7xFlip;
static bool m7yFlip;
static bool m7extBg;
// mode 7 internal
static int32_t m7startX;
static int32_t m7startY;
// windows
static WindowLayer windowLayer[6];
static uint8_t window1left;
static uint8_t window1right;
static uint8_t window2left;
static uint8_t window2right;
// color math
static uint8_t clipMode;
static uint8_t preventMathMode;
static bool addSubscreen;
static bool subtractColor;
static bool halfColor;
static bool mathEnabled[6];
static uint8_t fixedColorR;
static uint8_t fixedColorG;
static uint8_t fixedColorB;
// settings
static bool forcedBlank;
static uint8_t brightness;
static uint8_t mode;
static bool bg3priority;
static bool evenFrame;
// Parity of the buffer half to PRESENT, latched at vblank-start (frame complete).
// Decouples DrvDraw from the live evenFrame, which a large end-of-frame DMA can
// toggle by overshooting past vPos 0 into the next frame (NTSC: short vblank).
static bool displayEvenFrame;
static bool pseudoHires;
static bool overscan;
static bool frameOverscan; // if we are overscanning this frame (determined at 0,225)
static bool interlace;
static bool frameInterlace; // if we are interlacing this frame (determined at start vblank)
static bool directColor;
// latching
static uint16_t hCount;
static uint16_t vCount;
static bool hCountSecond;
static bool vCountSecond;
static bool countersLatched;
static uint8_t ppu1openBus;
static uint8_t ppu2openBus;
// super scope (zapper)
static uint16_t hScope;
static uint16_t vScope;
static bool bScopeLatch;

// pixel buffer (char)(xbgr) == (int)(xrgb) [int endianness]
// times 2 for even and odd frame
static uint8_t pixelBuffer[512 * 4 * 239 * 2];
static int outLutBrightness = -1; // brightness the output LUT was built for (-1: rebuild)
static uint64_t planarLut[256];     // bitplane byte -> 8 pixel bytes, leftmost pixel = bit 7
static uint64_t planarLutFlip[256]; // same, horizontally flipped (leftmost pixel = bit 0)

bool ppu_frameInterlace() {
	return frameInterlace;
}

bool ppu_evenFrame() {
	return evenFrame;
}

static inline void ppu_handlePixel(int x, uint32_t* dest, bool bHighRes, bool colorWindowState);
static inline int ppu_getPixel(int x, bool sub, int* r, int* g, int* b);
static uint16_t ppu_getOffsetValue(int col, int row);
static void ppu_decodeBgSliver(int x, int y, int nlayer, uint16_t* out, uint8_t* prio);
static void ppu_handleOPT(int nlayer, int* lx, int* ly);
static void ppu_calculateMode7Starts(int y);
static uint8_t ppu_getPixelForMode7(int x);
static inline bool ppu_getWindowState(int nlayer, int x);
static void ppu_evaluateSprites(int line);
static uint16_t ppu_getVramRemap();

void ppu_init(Snes* ssnes) {
  snes = ssnes;
}

void ppu_free() {
}

void ppu_reset() {
  for (int i = 0; i < 0x10; i++) {
	bright_lut[i] = (i * 0x10000) / 15;
  }
  for (int i = 0; i < 0x20*3; i++) {
	  if (i < 0x20) {
		  color_clamp_lut[i] = 0;
	  }
	  if (i >= 0x20 && i <= 0x3f) {
		  color_clamp_lut[i] = i - 0x20; // 0 - 1f
	  }
	  if (i >= 0x40) {
		  color_clamp_lut[i] = 0x1f;
	  }
  }
  memset(vram, 0, sizeof(vram));
  vramPointer = 0;
  vramIncrementOnHigh = false;
  vramIncrement = 1;
  vramRemapMode = 0;
  vramReadBuffer = 0;
  memset(cgram, 0, sizeof(cgram));
  cgramPointer = 0;
  cgramSecondWrite = false;
  cgramBuffer = 0;
  memset(oam, 0, sizeof(oam));
  memset(highOam, 0, sizeof(highOam));
  oamAdr = 0;
  oamAdrWritten = 0;
  oamInHigh = false;
  oamInHighWritten = false;
  oamSecondWrite = false;
  oamBuffer = 0;
  objPriority = false;
  objTileAdr1 = 0;
  objTileAdr2 = 0;
  objSize = 0;
  memset(objPixelBuffer, 0, sizeof(objPixelBuffer));
  memset(objPriorityBuffer, 0, sizeof(objPriorityBuffer));
  timeOver = false;
  rangeOver = false;
  objInterlace = false;
  for(int i = 0; i < 4; i++) {
    bgLayer[i].hScroll = 0;
    bgLayer[i].vScroll = 0;
    bgLayer[i].tilemapWider = false;
    bgLayer[i].tilemapHigher = false;
    bgLayer[i].tilemapAdr = 0;
    bgLayer[i].tileAdr = 0;
    bgLayer[i].bigTiles = false;
    bgLayer[i].mosaicEnabled = false;
  }
  scrollPrev = 0;
  scrollPrev2 = 0;
  mosaicSize = 1;
  mosaicStartLine = 1;
  for(int i = 0; i < 5; i++) {
    layer[i].mainScreenEnabled = false;
    layer[i].subScreenEnabled = false;
    layer[i].mainScreenWindowed = false;
    layer[i].subScreenWindowed = false;
  }
  memset(m7matrix, 0, sizeof(m7matrix));
  m7prev = 0;
  m7largeField = false;
  m7charFill = false;
  m7xFlip = false;
  m7yFlip = false;
  m7extBg = false;
  m7startX = 0;
  m7startY = 0;
  for(int i = 0; i < 6; i++) {
    windowLayer[i].window1enabled = false;
    windowLayer[i].window2enabled = false;
    windowLayer[i].window1inversed = false;
    windowLayer[i].window2inversed = false;
    windowLayer[i].maskLogic = 0;
  }
  window1left = 0;
  window1right = 0;
  window2left = 0;
  window2right = 0;
  clipMode = 0;
  preventMathMode = 0;
  addSubscreen = false;
  subtractColor = false;
  halfColor = false;
  memset(mathEnabled, 0, sizeof(mathEnabled));
  fixedColorR = 0;
  fixedColorG = 0;
  fixedColorB = 0;
  forcedBlank = true;
  brightness = 0;
  mode = 0;
  bg3priority = false;
  evenFrame = false;
  displayEvenFrame = false;
  pseudoHires = false;
  overscan = false;
  frameOverscan = false;
  interlace = false;
  frameInterlace = false;
  directColor = false;
  hCount = 0;
  vCount = 0;
  hCountSecond = false;
  vCountSecond = false;
  countersLatched = false;
  ppu1openBus = 0;
  ppu2openBus = 0;
  memset(pixelBuffer, 0, sizeof(pixelBuffer));
  outLutBrightness = -1;
  for(int v = 0; v < 256; v++) {
    planarLut[v] = planarLutFlip[v] = 0;
    for(int i = 0; i < 8; i++) {
      planarLut[v]     |= (uint64_t)((v >> (7 - i)) & 1) << (i * 8);
      planarLutFlip[v] |= (uint64_t)((v >> i) & 1) << (i * 8);
    }
  }
}

void ppu_handleState(StateHandler* sh) {
  sh_handleBools(sh,
    &vramIncrementOnHigh, &cgramSecondWrite, &oamInHigh, &oamInHighWritten, &oamSecondWrite,
    &objPriority, &timeOver, &rangeOver, &objInterlace, &m7largeField, &m7charFill,
    &m7xFlip, &m7yFlip, &m7extBg, &addSubscreen, &subtractColor, &halfColor,
    &mathEnabled[0], &mathEnabled[1], &mathEnabled[2], &mathEnabled[3], &mathEnabled[4],
    &mathEnabled[5], &forcedBlank, &bg3priority, &evenFrame, &pseudoHires, &overscan,
    &frameOverscan, &interlace, &frameInterlace, &directColor, &hCountSecond, &vCountSecond,
    &countersLatched, NULL
  );
  sh_handleBytes(sh,
    &vramRemapMode, &cgramPointer, &cgramBuffer, &oamAdr, &oamAdrWritten, &oamBuffer,
    &objSize, &scrollPrev, &scrollPrev2, &mosaicSize, &mosaicStartLine, &m7prev,
    &window1left, &window1right, &window2left, &window2right, &clipMode, &preventMathMode,
    &fixedColorR, &fixedColorG, &fixedColorB, &brightness, &mode,
    &ppu1openBus, &ppu2openBus, NULL
  );
  sh_handleWords(sh,
    &vramPointer, &vramIncrement, &vramReadBuffer, &objTileAdr1, &objTileAdr2,
    &hCount, &vCount, NULL
  );
  sh_handleWordsS(sh,
    &m7matrix[0], &m7matrix[1], &m7matrix[2], &m7matrix[3], &m7matrix[4], &m7matrix[5],
    &m7matrix[6], &m7matrix[7], NULL
  );
  sh_handleIntsS(sh, &m7startX, &m7startY, NULL);
  for(int i = 0; i < 4; i++) {
    sh_handleBools(sh,
      &bgLayer[i].tilemapWider, &bgLayer[i].tilemapHigher, &bgLayer[i].bigTiles,
      &bgLayer[i].mosaicEnabled, NULL
    );
    sh_handleWords(sh,
      &bgLayer[i].hScroll, &bgLayer[i].vScroll, &bgLayer[i].tilemapAdr, &bgLayer[i].tileAdr, NULL
    );
  }
  for(int i = 0; i < 5; i++) {
    sh_handleBools(sh,
      &layer[i].mainScreenEnabled, &layer[i].subScreenEnabled, &layer[i].mainScreenWindowed,
      &layer[i].subScreenWindowed, NULL
    );
  }
  for(int i = 0; i < 6; i++) {
    sh_handleBools(sh,
      &windowLayer[i].window1enabled, &windowLayer[i].window1inversed, &windowLayer[i].window2enabled,
      &windowLayer[i].window2inversed, NULL
    );
    sh_handleBytes(sh, &windowLayer[i].maskLogic, NULL);
  }
  sh_handleWordArray(sh, vram, 0x8000);
  sh_handleWordArray(sh, cgram, 0x100);
  sh_handleWordArray(sh, oam, 0x100);
  sh_handleByteArray(sh, highOam, 0x20);
  sh_handleByteArray(sh, objPixelBuffer, 256);
  sh_handleByteArray(sh, objPriorityBuffer, 256);
}

bool ppu_checkOverscan() {
  // called at (0,225)
  frameOverscan = overscan; // set if we have a overscan-frame
  return frameOverscan;
}

void ppu_handleVblank() {
  // called either right after ppu_checkOverscan at (0,225), or at (0,240)
  if(!forcedBlank) {
    oamAdr = oamAdrWritten;
    oamInHigh = oamInHighWritten;
    oamSecondWrite = false;
  }
  frameInterlace = interlace; // set if we have a interlaced frame
  // Latch presentation parity now (active display is complete). A subsequent
  // end-of-frame DMA may overshoot past vPos 0 and toggle evenFrame before
  // DrvDraw runs; presenting via this latch keeps the correct buffer half.
  displayEvenFrame = evenFrame;
  ppu_latchScopeCheck(true); // reset scope latch if it was not hit this frame
}

void ppu_handleFrameStart() {
  // called at (0, 0)
  mosaicStartLine = 1;
  rangeOver = false;
  timeOver = false;
  evenFrame = !evenFrame;
}

void ppu_latchMode7(int line) {
  if(mode == 7) ppu_calculateMode7Starts(line);
}

// ---------------------------------------------------------------------------
// Line renderer.
// The whole line is rendered at once with PPU state frozen, so each BG layer
// is rendered into a 256-px line buffer first (one tilemap + bitplane fetch per
// 8-px tile sliver instead of per pixel), window masks are built once per line,
// the per-mode layer list is pre-filtered for main/sub screen enables, and the
// final RGB conversion uses a 32-entry LUT instead of 6 multiplies per pixel.
// Output is identical to the old per-pixel path.
// ---------------------------------------------------------------------------

typedef struct LineSlot {
  uint8_t layer;    // 0-3 bg, 4 sprites
  uint8_t prio;
  uint8_t windowed;
  uint8_t buf;      // which bg line buffer: 0 = main/shared, 1 = hires subscreen
} LineSlot;

static uint16_t bgLinePix[2][4][256]; // [buf][layer][x]
static uint8_t  bgLinePri[2][4][256];
static uint8_t  m7LineRaw[256];
static uint8_t  winLine[6][256];
static LineSlot mainSlots[12];
static LineSlot subSlots[12];
static int      mainSlotCount;
static int      subSlotCount;
static uint32_t lineActMode;
static uint32_t outLut[32];           // 5-bit channel -> 8-bit, scaled by brightness

static void ppu_renderBgLine(int nlayer, int y, bool sub, uint16_t* pix, uint8_t* pri) {
  const BgLayer* bg = &bgLayer[nlayer];
  const bool mos = bg->mosaicEnabled && mosaicSize > 1;
  const bool hires = (mode == 5 || mode == 6);
  const bool opt = (mode == 2 || mode == 4 || mode == 6);
  const int hiresAdd = (sub || bg->mosaicEnabled) ? 0 : 1;

  int ly0 = y;
  if(mos) ly0 -= (ly0 - mosaicStartLine) % mosaicSize;
  if(hires && interlace) {
    ly0 *= 2;
    ly0 += (evenFrame || bg->mosaicEnabled) ? 0 : 1;
  }
  ly0 += bg->vScroll;

  int lastKey = -1;
  uint16_t sliver[8] = {0};
  uint8_t sliverPri = 0;

  if(!mos && !hires && !opt) {
    // common case: consecutive pixels walk consecutive lx, copy whole slivers
    const int ly = ly0 & 0x3ff;
    int lx = bg->hScroll;
    int x = 0;
    while(x < 256) {
      const int mlx = lx & 0x3ff;
      ppu_decodeBgSliver(mlx, ly, nlayer, sliver, &sliverPri);
      const int off = mlx & 7;
      int n = 8 - off;
      if(n > 256 - x) n = 256 - x;
      memcpy(&pix[x], &sliver[off], n * sizeof(uint16_t));
      memset(&pri[x], sliverPri, n);
      x += n;
      lx += n;
    }
    return;
  }

  for(int x = 0; x < 256; x++) {
    int lx = mos ? x - (x % mosaicSize) : x;
    lx += bg->hScroll;
    if(hires) lx = lx * 2 + hiresAdd;
    int ly = ly0;
    if(opt) ppu_handleOPT(nlayer, &lx, &ly);
    lx &= 0x3ff;
    ly &= 0x3ff;
    const int key = (ly << 7) | (lx >> 3);
    if(key != lastKey) {
      ppu_decodeBgSliver(lx, ly, nlayer, sliver, &sliverPri);
      lastKey = key;
    }
    pix[x] = sliver[lx & 7];
    pri[x] = sliverPri;
  }
}

static void ppu_renderMode7Layer(int nlayer, uint16_t* pix, uint8_t* pri) {
  const bool mos = bgLayer[nlayer].mosaicEnabled && mosaicSize > 1;
  for(int x = 0; x < 256; x++) {
    const uint8_t raw = m7LineRaw[mos ? x - (x % mosaicSize) : x];
    if(nlayer == 1) {
      // EXTBG: bit 7 is priority
      pix[x] = raw & 0x7f;
      pri[x] = raw >> 7;
    } else {
      // BG1 in mode 7 ignores priority; its slot priority is always 0 in the tables
      pix[x] = raw;
      pri[x] = 0;
    }
  }
}

static void ppu_buildWindowLine(int n) {
  const WindowLayer* w = &windowLayer[n];
  if(!w->window1enabled && !w->window2enabled) {
    memset(winLine[n], 0, 256);
    return;
  }
  for(int x = 0; x < 256; x++) winLine[n][x] = ppu_getWindowState(n, x);
}

static int ppu_buildSlots(LineSlot* slots, bool sub, bool hiresSub) {
  int count = 0;
  for(int i = 0; i < layerCountPerMode[lineActMode]; i++) {
    const int curLayer = layersPerMode[lineActMode][i];
    const bool enabled = sub ? layer[curLayer].subScreenEnabled : layer[curLayer].mainScreenEnabled;
    if(!enabled) continue;
    slots[count].layer = curLayer;
    slots[count].prio = prioritysPerMode[lineActMode][i];
    slots[count].windowed = sub ? layer[curLayer].subScreenWindowed : layer[curLayer].mainScreenWindowed;
    slots[count].buf = (hiresSub && curLayer < 4) ? 1 : 0;
    count++;
  }
  return count;
}

void ppu_runLine(int line) {
  // called for lines 1-224/239
  // evaluate sprites
  memset(objPixelBuffer, 0, sizeof(objPixelBuffer));
  if(!forcedBlank) ppu_evaluateSprites(line - 1);
  if (!pBurnDraw) { return;} /// super speeeeeeeeeeeeeeeeeeeeeeeeeeeeeed!!!!
  // actual line
  //  if(mode == 7) ppu_calculateMode7Starts(line); // note: latched at hPos == 22!

  uint32_t *dest = (uint32_t*)&pixelBuffer[((line - 1) + (evenFrame ? 0 : 239)) * 2048];

  if(forcedBlank) {
    memset(dest, 0, 2048);
    return;
  }

  if(brightness != outLutBrightness) {
    outLutBrightness = brightness;
    for(int c = 0; c < 32; c++) {
      outLut[c] = (UINT8)((((c << 3) | (c >> 2)) * bright_lut[brightness]) >> 16);
    }
  }

  lineActMode = mode == 1 && bg3priority ? 8 : mode;
  lineActMode = mode == 7 && m7extBg ? 9 : lineActMode;

  const bool bHighRes = pseudoHires || mode == 5 || mode == 6;
  const bool hiresSub = (mode == 5 || mode == 6);     // subscreen bg pixels differ from main
  const bool needSub = addSubscreen || bHighRes;       // subscreen can be fetched at all

  mainSlotCount = ppu_buildSlots(mainSlots, false, false);
  subSlotCount = needSub ? ppu_buildSlots(subSlots, true, hiresSub) : 0;

  // figure out which bg buffers and window masks this line needs
  bool needBuf[2][4] = {{false}};
  bool needWin[6] = {false};
  for(int i = 0; i < mainSlotCount; i++) {
    if(mainSlots[i].layer < 4) needBuf[0][mainSlots[i].layer] = true;
    if(mainSlots[i].windowed) needWin[mainSlots[i].layer] = true;
  }
  for(int i = 0; i < subSlotCount; i++) {
    if(subSlots[i].layer < 4) needBuf[subSlots[i].buf][subSlots[i].layer] = true;
    if(subSlots[i].windowed) needWin[subSlots[i].layer] = true;
  }
  const bool useColorWindow = (clipMode == 1 || clipMode == 2 || preventMathMode == 1 || preventMathMode == 2);
  if(useColorWindow) needWin[5] = true;

  for(int n = 0; n < 6; n++) {
    if(needWin[n]) ppu_buildWindowLine(n);
  }

  if(mode == 7) {
    if(needBuf[0][0] || needBuf[0][1]) {
      for(int x = 0; x < 256; x++) m7LineRaw[x] = ppu_getPixelForMode7(x);
    }
    for(int l = 0; l < 2; l++) {
      if(needBuf[0][l]) ppu_renderMode7Layer(l, bgLinePix[0][l], bgLinePri[0][l]);
    }
  } else {
    for(int l = 0; l < 4; l++) {
      if(needBuf[0][l]) ppu_renderBgLine(l, line, false, bgLinePix[0][l], bgLinePri[0][l]);
      if(needBuf[1][l]) ppu_renderBgLine(l, line, true, bgLinePix[1][l], bgLinePri[1][l]);
    }
  }

  for(int x = 0; x < 256; x++) {
    ppu_handlePixel(x, &dest[x * 2], bHighRes, useColorWindow ? winLine[5][x] : 0);
  }
}

static inline void ppu_handlePixel(int x, uint32_t* dest, bool bHighRes, bool colorWindowState) {
  int r = 0, r2 = 0;
  int g = 0, g2 = 0;
  int b = 0, b2 = 0;
  bool bhalfColor = halfColor;

  int mainLayer = ppu_getPixel(x, false, &r, &g, &b);
  bool bClipIfHires = false;
  if(
    clipMode == 3 ||
    (clipMode == 2 && colorWindowState) ||
    (clipMode == 1 && !colorWindowState)
  ) {
    if (clipMode < 3) bhalfColor = false;
    r = 0;
    g = 0;
    b = 0;
    bClipIfHires = true;
  }
  int secondLayer = 5; // backdrop
  bool bmathEnabled = mainLayer < 6 && mathEnabled[mainLayer] && !(
    preventMathMode == 3 ||
    (preventMathMode == 2 && colorWindowState) ||
    (preventMathMode == 1 && !colorWindowState)
  );
  if((bmathEnabled && addSubscreen) || bHighRes) {
    secondLayer = ppu_getPixel(x, true, &r2, &g2, &b2);
    if (bHighRes && bClipIfHires) { r2 = g2 = b2 = 0; } // jpark hires odd pixels border clipping
  }
  // TODO: subscreen pixels can be clipped to black as well (done, line above -dink)
  // TODO: math for subscreen pixels (add/sub sub to main, in hires mode) (done, partially: only add/sub subscreen with fixedcolor for now -dink)
  if(bmathEnabled) {
    if(subtractColor) {
      if (addSubscreen && secondLayer != 5) {
        r -= r2;
        g -= g2;
        b -= b2;
      } else {
        r -= fixedColorR;
        g -= fixedColorG;
        b -= fixedColorB;
        if (bHighRes) {
          r2 = color_clamp_lut_i20[r2 - fixedColorR];
          g2 = color_clamp_lut_i20[g2 - fixedColorG];
          b2 = color_clamp_lut_i20[b2 - fixedColorB];
        }
      }
    } else {
      if (addSubscreen && secondLayer != 5) {
        r += r2;
        g += g2;
        b += b2;
      } else {
        r += fixedColorR;
        g += fixedColorG;
        b += fixedColorB;
        if (bHighRes) {
          r2 = color_clamp_lut_i20[r2 + fixedColorR];
          g2 = color_clamp_lut_i20[g2 + fixedColorG];
          b2 = color_clamp_lut_i20[b2 + fixedColorB];
        }
      }
    }
    if(bhalfColor && (secondLayer != 5 || !addSubscreen)) {
      r >>= 1;
      g >>= 1;
      b >>= 1;
    }
    r = color_clamp_lut_i20[r];
    g = color_clamp_lut_i20[g];
    b = color_clamp_lut_i20[b];
  }
  if(pseudoHires && mode < 5) {
    r = r2 = (r + r2) >> 1;
    b = b2 = (b + b2) >> 1;
    g = g2 = (g + g2) >> 1;
  }

  const uint32_t c1 = outLut[b] | (outLut[g] << 8) | (outLut[r] << 16);
  if(bHighRes) {
    dest[0] = outLut[b2] | (outLut[g2] << 8) | (outLut[r2] << 16);
  } else {
    dest[0] = c1;
  }
  dest[1] = c1;
}

static inline int ppu_getPixel(int x, bool sub, int* r, int* g, int* b) {
  // figure out which color is on this location on main- or subscreen, sets it in r, g, b
  // returns which layer it is: 0-3 for bg layer, 4 or 6 for sprites (depending on palette), 5 for backdrop
  const LineSlot* slots = sub ? subSlots : mainSlots;
  const int count = sub ? subSlotCount : mainSlotCount;
  uint32_t nlayer = 5;
  uint32_t pixel = 0;

  for(int i = 0; i < count; i++) {
    const int curLayer = slots[i].layer;
    if(slots[i].windowed && winLine[curLayer][x]) continue;
    if(curLayer < 4) {
      const int buf = slots[i].buf;
      if(bgLinePri[buf][curLayer][x] == slots[i].prio) pixel = bgLinePix[buf][curLayer][x];
    } else {
      if(objPriorityBuffer[x] == slots[i].prio) pixel = objPixelBuffer[x];
    }
    if(pixel) {
      nlayer = curLayer;
      break;
    }
  }
  if(directColor && nlayer < 4 && bitDepthsPerMode[lineActMode][nlayer] == 8) {
    *r = ((pixel & 0x7) << 2) | ((pixel & 0x100) >> 7);
    *g = ((pixel & 0x38) >> 1) | ((pixel & 0x200) >> 8);
    *b = ((pixel & 0xc0) >> 3) | ((pixel & 0x400) >> 8);
  } else {
    uint16_t color = cgram[pixel & 0xff];
    *r = color & 0x1f;
    *g = (color >> 5) & 0x1f;
    *b = (color >> 10) & 0x1f;
  }
  if(nlayer == 4 && pixel < 0xc0) nlayer = 6; // sprites with palette color < 0xc0
  return nlayer;
}

static void ppu_handleOPT(int nlayer, int* lx, int* ly) {
  int x = *lx;
  int y = *ly;
  int column = 0;
  if(mode == 6) {
    column = ((x - (x & 0xf)) - ((bgLayer[nlayer].hScroll * 2) & 0xfff0)) >> 4;
  } else {
    column = ((x - (x & 0x7)) - (bgLayer[nlayer].hScroll & 0xfff8)) >> 3;
  }
  if(column > 0) {
    // fetch offset values from nlayer 3 tilemap
    int valid = nlayer == 0 ? 0x2000 : 0x4000;
    uint16_t hOffset = ppu_getOffsetValue(column - 1, 0);
    uint16_t vOffset = 0;
    if(mode == 4) {
      if(hOffset & 0x8000) {
        vOffset = hOffset;
        hOffset = 0;
      }
    } else {
      vOffset = ppu_getOffsetValue(column - 1, 1);
    }
    if(mode == 6) {
      // TODO: not sure if correct
      if(hOffset & valid) *lx = (((hOffset & 0x3f8) + (column * 8)) * 2) | (x & 0xf);
    } else {
      if(hOffset & valid) *lx = ((hOffset & 0x3f8) + (column * 8)) | (x & 0x7);
    }
    // TODO: not sure if correct for interlace
    if(vOffset & valid) *ly = (vOffset & 0x3ff) + (y - bgLayer[nlayer].vScroll);
  }
}

static uint16_t ppu_getOffsetValue(int col, int row) {
  int x = col * 8 + bgLayer[2].hScroll;
  int y = row * 8 + bgLayer[2].vScroll;
  int tileBits = bgLayer[2].bigTiles ? 4 : 3;
  int tileHighBit = bgLayer[2].bigTiles ? 0x200 : 0x100;
  uint16_t tilemapAdr = bgLayer[2].tilemapAdr + (((y >> tileBits) & 0x1f) << 5 | ((x >> tileBits) & 0x1f));
  if((x & tileHighBit) && bgLayer[2].tilemapWider) tilemapAdr += 0x400;
  if((y & tileHighBit) && bgLayer[2].tilemapHigher) tilemapAdr += bgLayer[2].tilemapWider ? 0x800 : 0x400;
  return vram[tilemapAdr & 0x7fff];
}

static void ppu_decodeBgSliver(int x, int y, int nlayer, uint16_t* out, uint8_t* prio) {
  // decodes the 8-pixel tile sliver containing (x, y); out[i] is the pixel at (x & ~7) + i
  // figure out address of tilemap word and read it
  bool wideTiles = bgLayer[nlayer].bigTiles || mode == 5 || mode == 6;
  int tileBitsX = wideTiles ? 4 : 3;
  int tileHighBitX = wideTiles ? 0x200 : 0x100;
  int tileBitsY = bgLayer[nlayer].bigTiles ? 4 : 3;
  int tileHighBitY = bgLayer[nlayer].bigTiles ? 0x200 : 0x100;
  uint16_t tilemapAdr = bgLayer[nlayer].tilemapAdr + (((y >> tileBitsY) & 0x1f) << 5 | ((x >> tileBitsX) & 0x1f));
  if((x & tileHighBitX) && bgLayer[nlayer].tilemapWider) tilemapAdr += 0x400;
  if((y & tileHighBitY) && bgLayer[nlayer].tilemapHigher) tilemapAdr += bgLayer[nlayer].tilemapWider ? 0x800 : 0x400;
  uint16_t tile = vram[tilemapAdr & 0x7fff];
  // check priority, get palette
  int tilePrio = (tile >> 13) & 1;
  int paletteNum = (tile & 0x1c00) >> 10;
  // figure out row within tile
  int row = (tile & 0x8000) ? (y & 0x7)^7 : (y & 0x7);
  int tileNum = tile & 0x3ff;
  if(wideTiles) {
    // if unflipped right half of tile, or flipped left half of tile
    if(((bool) (x & 8)) ^ ((bool) (tile & 0x4000))) tileNum += 1;
  }
  if(bgLayer[nlayer].bigTiles) {
    // if unflipped bottom half of tile, or flipped upper half of tile
    if(((bool) (y & 8)) ^ ((bool) (tile & 0x8000))) tileNum += 0x10;
  }
  // read tiledata, ajust palette for mode 0
  const int bitDepth = bitDepthsPerMode[mode][nlayer];
  if(mode == 0) paletteNum += 8 * nlayer;
  const uint16_t base_addr = bgLayer[nlayer].tileAdr + ((tileNum & 0x3ff) * 4 * bitDepth);
  uint32_t p0 = 0, p1 = 0, p2 = 0, p3 = 0;
  switch (bitDepth) {
    case 8:
      p3 = vram[(base_addr + 24 + row) & 0x7fff];
      p2 = vram[(base_addr + 16 + row) & 0x7fff];
      // fallthrough
    case 4:
      p1 = vram[(base_addr + 8 + row) & 0x7fff];
      // fallthrough
    case 2:
      p0 = vram[(base_addr + row) & 0x7fff];
      break;
  }
  // planar -> chunky: each LUT entry spreads one bitplane byte into 8 pixel bytes
  const uint64_t* lut = (tile & 0x4000) ? planarLutFlip : planarLut;
  uint64_t px = lut[p0 & 0xff] | (lut[p0 >> 8] << 1);
  if(bitDepth >= 4) px |= (lut[p1 & 0xff] << 2) | (lut[p1 >> 8] << 3);
  if(bitDepth == 8) px |= (lut[p2 & 0xff] << 4) | (lut[p2 >> 8] << 5) | (lut[p3 & 0xff] << 6) | (lut[p3 >> 8] << 7);
  if(px == 0) {
    // fully transparent sliver
    memset(out, 0, 8 * sizeof(uint16_t));
  } else {
    const int palBase = paletteNum << bitDepth;
    for(int i = 0; i < 8; i++) {
      // cgram index, or 0 if transparent, palette number in bits 10-8 for 8bpp layers
      const int pixel = (px >> (i * 8)) & 0xff;
      out[i] = (pixel == 0) ? 0 : palBase + pixel;
    }
  }
  *prio = tilePrio;
}

static void ppu_calculateMode7Starts(int y) {
  // expand 13-bit values to signed values
  int hScroll = ((int16_t) (m7matrix[6] << 3)) >> 3;
  int vScroll = ((int16_t) (m7matrix[7] << 3)) >> 3;
  int xCenter = ((int16_t) (m7matrix[4] << 3)) >> 3;
  int yCenter = ((int16_t) (m7matrix[5] << 3)) >> 3;
  // do calculation
  int clippedH = hScroll - xCenter;
  int clippedV = vScroll - yCenter;
  clippedH = (clippedH & 0x2000) ? (clippedH | ~1023) : (clippedH & 1023);
  clippedV = (clippedV & 0x2000) ? (clippedV | ~1023) : (clippedV & 1023);
  if(bgLayer[0].mosaicEnabled && mosaicSize > 1) {
    y -= (y - mosaicStartLine) % mosaicSize;
  }
  uint8_t ry = m7yFlip ? 255 - y : y;
  m7startX = (
    ((m7matrix[0] * clippedH) & ~63) +
    ((m7matrix[1] * ry) & ~63) +
    ((m7matrix[1] * clippedV) & ~63) +
    (xCenter << 8)
  );
  m7startY = (
    ((m7matrix[2] * clippedH) & ~63) +
    ((m7matrix[3] * ry) & ~63) +
    ((m7matrix[3] * clippedV) & ~63) +
    (yCenter << 8)
  );
}

static uint8_t ppu_getPixelForMode7(int x) {
  // returns the raw 8-bit mode 7 pixel; EXTBG priority/masking is applied by ppu_renderMode7Layer
  uint8_t rx = m7xFlip ? 255 - x : x;
  int xPos = (m7startX + m7matrix[0] * rx) >> 8;
  int yPos = (m7startY + m7matrix[2] * rx) >> 8;
  bool outsideMap = xPos < 0 || xPos >= 1024 || yPos < 0 || yPos >= 1024;
  xPos &= 0x3ff;
  yPos &= 0x3ff;
  if(!m7largeField) outsideMap = false;
  uint8_t tile = outsideMap ? 0 : vram[(yPos >> 3) * 128 + (xPos >> 3)] & 0xff;
  uint8_t pixel = outsideMap && !m7charFill ? 0 : vram[tile * 64 + (yPos & 7) * 8 + (xPos & 7)] >> 8;
  return pixel;
}

static inline bool ppu_getWindowState(int nlayer, int x) {
  if(!windowLayer[nlayer].window1enabled && !windowLayer[nlayer].window2enabled) {
    return false;
  }
  if(windowLayer[nlayer].window1enabled && !windowLayer[nlayer].window2enabled) {
    bool test = x >= window1left && x <= window1right;
    return windowLayer[nlayer].window1inversed ? !test : test;
  }
  if(!windowLayer[nlayer].window1enabled && windowLayer[nlayer].window2enabled) {
    bool test = x >= window2left && x <= window2right;
    return windowLayer[nlayer].window2inversed ? !test : test;
  }
  bool test1 = x >= window1left && x <= window1right;
  bool test2 = x >= window2left && x <= window2right;
  if(windowLayer[nlayer].window1inversed) test1 = !test1;
  if(windowLayer[nlayer].window2inversed) test2 = !test2;
  switch(windowLayer[nlayer].maskLogic) {
    case 0: return test1 || test2;
    case 1: return test1 && test2;
    case 2: return test1 != test2;
    case 3: return test1 == test2;
  }
  return false;
}

static void ppu_evaluateSprites(int line) {
  // TODO: rectangular sprites
  uint8_t index = objPriority ? (oamAdr & 0xfe) : 0;
  int spritesFound = 0;
  int tilesFound = 0;
  uint8_t foundSprites[32] = {};
  // iterate over oam to find sprites in range
  for(int i = 0; i < 128; i++) {
    uint8_t y = oam[index] >> 8;
    // check if the sprite is on this line and get the sprite size
    uint8_t row = line - y;
    int spriteSize = spriteSizes[objSize][(highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    int spriteHeight = objInterlace ? spriteSize / 2 : spriteSize;
    if(row < spriteHeight) {
      // in y-range, get the x location, using the high bit as well
      int x = oam[index] & 0xff;
	  x |= ((highOam[index >> 3] >> (index & 7)) & 1) << 8;
      if(x > 255) x -= 512;
      // if in x-range, record
      if(x > -spriteSize || x == -256) {
        // break if we found 32 sprites already
        spritesFound++;
        if(spritesFound > 32) {
          rangeOver = true;
          spritesFound = 32;
          break;
        }
        foundSprites[spritesFound - 1] = index;
      }
    }
    index += 2;
  }
  // iterate over found sprites backwards to fetch max 34 tile slivers
  for(int i = spritesFound; i > 0; i--) {
    index = foundSprites[i - 1];
    uint8_t y = oam[index] >> 8;
    uint8_t row = line - y;
    int spriteSize = spriteSizes[objSize][(highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    int x = oam[index] & 0xff;
    x |= ((highOam[index >> 3] >> (index & 7)) & 1) << 8;
    if(x > 255) x -= 512;
    if(x > -spriteSize) {
      // update row according to obj-interlace
      if(objInterlace) row = row * 2 + (evenFrame ? 0 : 1);
      // get some data for the sprite and y-flip row if needed
      int tile = oam[index + 1] & 0xff;
      int palette = (oam[index + 1] & 0xe00) >> 9;
      bool hFlipped = oam[index + 1] & 0x4000;
      if(oam[index + 1] & 0x8000) row = spriteSize - 1 - row;
      // fetch all tiles in x-range
      for(int col = 0; col < spriteSize; col += 8) {
        if(col + x > -8 && col + x < 256) {
          // break if we found > 34 8*1 slivers already
          tilesFound++;
          if(tilesFound > 34) {
            timeOver = true;
            break;
          }
          // figure out which tile this uses, looping within 16x16 pages, and get it's data
          int usedCol = hFlipped ? spriteSize - 1 - col : col;
          uint8_t usedTile = (((tile >> 4) + (row / 8)) << 4) | (((tile & 0xf) + (usedCol / 8)) & 0xf);
          uint16_t objAdr = (oam[index + 1] & 0x100) ? objTileAdr2 : objTileAdr1;
          uint16_t plane1 = vram[(objAdr + usedTile * 16 + (row & 0x7)) & 0x7fff];
          uint16_t plane2 = vram[(objAdr + usedTile * 16 + 8 + (row & 0x7)) & 0x7fff];
          // go over each pixel
          for(int px = 0; px < 8; px++) {
            int shift = hFlipped ? px : 7 - px;
            int pixel = (plane1 >> shift) & 1;
            pixel |= ((plane1 >> (8 + shift)) & 1) << 1;
            pixel |= ((plane2 >> shift) & 1) << 2;
            pixel |= ((plane2 >> (8 + shift)) & 1) << 3;
            // draw it in the buffer if there is a pixel here
            int screenCol = col + x + px;
            if(pixel > 0 && screenCol >= 0 && screenCol < 256) {
              objPixelBuffer[screenCol] = 0x80 + 16 * palette + pixel;
              objPriorityBuffer[screenCol] = (oam[index + 1] & 0x3000) >> 12;
            }
          }
        }
      }
      if(tilesFound > 34) break; // break out of sprite-loop if max tiles found
    }
  }
}

static inline uint16_t ppu_getVramRemap() {
  const uint16_t adr = vramPointer;
  switch(vramRemapMode) {
    case 0: return adr;
    case 1: return (adr & 0xff00) | ((adr & 0xe0) >> 5) | ((adr & 0x1f) << 3);
    case 2: return (adr & 0xfe00) | ((adr & 0x1c0) >> 6) | ((adr & 0x3f) << 3);
    case 3: return (adr & 0xfc00) | ((adr & 0x380) >> 7) | ((adr & 0x7f) << 3);
  }
  return adr;
}

void ppu_latchHV() {
  hCount = snes->hPos / 4;
  vCount = snes->vPos;
  countersLatched = true;
}

void ppu_latchScope(int x, int y) {
	hScope = (0x28 + x) * 4; // x -> cycle
	vScope = y * (ppu_checkOverscan() ? 240 : 225) / 255;
	//bprintf (0, _T("latch scope @ %d,%d  (cycle %d)\n"), x, y, hScope);
	bScopeLatch = true;
}

void ppu_latchScopeCheck(bool reset) {
	if (bScopeLatch) {
		if ((snes->vPos == vScope && snes->hPos >= hScope) || snes->vPos > vScope) {
			hCount = hScope / 4;
			vCount = vScope;
			countersLatched = true;
			bScopeLatch = false;
		}
		if (reset) {
			bScopeLatch = false;
		}
	}
}

uint8_t ppu_read(uint8_t adr) {
  switch(adr) {
    case 0x04: case 0x14: case 0x24:
    case 0x05: case 0x15: case 0x25:
    case 0x06: case 0x16: case 0x26:
    case 0x08: case 0x18: case 0x28:
    case 0x09: case 0x19: case 0x29:
    case 0x0a: case 0x1a: case 0x2a: {
      return ppu1openBus;
    }
    case 0x34:
    case 0x35:
    case 0x36: {
      int result = m7matrix[0] * (m7matrix[1] >> 8);
      ppu1openBus = (result >> (8 * (adr - 0x34))) & 0xff;
      return ppu1openBus;
    }
    case 0x37: {
      if (snes->ppuLatch) {
        ppu_latchHV();
      }
      return snes->openBus;
    }
    case 0x38: {
      uint8_t ret = 0;
      if(oamInHigh) {
        ret = highOam[((oamAdr & 0xf) << 1) | oamSecondWrite];
        if(oamSecondWrite) {
          oamAdr++;
          if(oamAdr == 0) oamInHigh = false;
        }
      } else {
        if(!oamSecondWrite) {
          ret = oam[oamAdr] & 0xff;
        } else {
          ret = oam[oamAdr++] >> 8;
          if(oamAdr == 0) oamInHigh = true;
        }
      }
      oamSecondWrite = !oamSecondWrite;
      ppu1openBus = ret;
      return ret;
    }
    case 0x39: {
      uint16_t val = vramReadBuffer;
      if(!vramIncrementOnHigh) {
        vramReadBuffer = vram[ppu_getVramRemap() & 0x7fff];
        vramPointer += vramIncrement;
      }
      ppu1openBus = val & 0xff;
      return val & 0xff;
    }
    case 0x3a: {
      uint16_t val = vramReadBuffer;
      if(vramIncrementOnHigh) {
        vramReadBuffer = vram[ppu_getVramRemap() & 0x7fff];
        vramPointer += vramIncrement;
      }
      ppu1openBus = val >> 8;
      return val >> 8;
    }
    case 0x3b: {
      uint8_t ret = 0;
      if(!cgramSecondWrite) {
        ret = cgram[cgramPointer] & 0xff;
      } else {
        ret = ((cgram[cgramPointer++] >> 8) & 0x7f) | (ppu2openBus & 0x80);
      }
      cgramSecondWrite = !cgramSecondWrite;
      ppu2openBus = ret;
      return ret;
    }
    case 0x3c: {
      uint8_t val = 0;
      ppu_latchScopeCheck(false);
	  if(hCountSecond) {
        val = ((hCount >> 8) & 1) | (ppu2openBus & 0xfe);
      } else {
        val = hCount & 0xff;
      }
      hCountSecond = !hCountSecond;
      ppu2openBus = val;
      return val;
    }
    case 0x3d: {
      uint8_t val = 0;
      ppu_latchScopeCheck(false);
      if(vCountSecond) {
        val = ((vCount >> 8) & 1) | (ppu2openBus & 0xfe);
      } else {
        val = vCount & 0xff;
      }
      vCountSecond = !vCountSecond;
      ppu2openBus = val;
      return val;
    }
    case 0x3e: {
      uint8_t val = 0x1; // ppu1 version (4 bit)
      val |= ppu1openBus & 0x10;
      val |= rangeOver << 6;
      val |= timeOver << 7;
      ppu1openBus = val;
      return val;
    }
    case 0x3f: {
      uint8_t val = 0x3; // ppu2 version (4 bit)
      ppu_latchScopeCheck(false);
      val |= snes->palTiming << 4; // ntsc/pal
      val |= ppu2openBus & 0x20;
      val |= countersLatched << 6;
      val |= evenFrame << 7;

      if (snes->ppuLatch) {
        countersLatched = false;
        hCountSecond = false;
        vCountSecond = false;
      }
      ppu2openBus = val;
      return val;
    }
    default: {
      return snes->openBus;
    }
  }
}

void ppu_write(uint8_t adr, uint8_t val) {
  switch(adr) {
    case 0x00: {
      // TODO: oam address reset when written on first line of vblank, (and when forced blank is disabled?)
      brightness = val & 0xf;
      forcedBlank = val & 0x80;
      break;
    }
    case 0x01: {
      objSize = val >> 5;
      objTileAdr1 = (val & 7) << 13;
      objTileAdr2 = objTileAdr1 + (((val & 0x18) + 8) << 9);
      break;
    }
    case 0x02: {
      oamAdr = val;
      oamAdrWritten = oamAdr;
      oamInHigh = oamInHighWritten;
      oamSecondWrite = false;
      break;
    }
    case 0x03: {
      objPriority = val & 0x80;
      oamInHigh = val & 1;
      oamInHighWritten = oamInHigh;
      oamAdr = oamAdrWritten;
      oamSecondWrite = false;
      break;
    }
    case 0x04: {
      //bprintf(0, _T("oamdata_w: %x @ %x (buf: %x)  %d,%d  (high: %x  second: %x)\n"), val, oamAdr, oamBuffer, snes->hPos / 4, snes->vPos, oamInHigh, oamSecondWrite);
      if (!snes->inVblank && !forcedBlank && (snes->vramhack & 2)) { // hack for uniracers
        oamInHigh  = true;
        oamSecondWrite = false;
        oamBuffer = val;
        oamAdr = 0xc;
      }
      if(oamInHigh) {
        highOam[((oamAdr & 0xf) << 1) | oamSecondWrite] = val;
        if(oamSecondWrite) {
          oamAdr++;
          if(oamAdr == 0) oamInHigh = false;
        }
      } else {
        if(!oamSecondWrite) {
          oamBuffer = val;
        } else {
          oam[oamAdr++] = (val << 8) | oamBuffer;
          if(oamAdr == 0) oamInHigh = true;
        }
      }
      oamSecondWrite = !oamSecondWrite;
      break;
    }
    case 0x05: {
	  mode = val & 0x7;
	  //extern int counter;
	  //if (counter) bprintf(0, _T("ppu MODE  %x\n"), mode);
	  bg3priority = val & 0x8;
      bgLayer[0].bigTiles = val & 0x10;
      bgLayer[1].bigTiles = val & 0x20;
      bgLayer[2].bigTiles = val & 0x40;
      bgLayer[3].bigTiles = val & 0x80;
      break;
    }
    case 0x06: {
      // TODO: mosaic line reset specifics
      bgLayer[0].mosaicEnabled = val & 0x1;
      bgLayer[1].mosaicEnabled = val & 0x2;
      bgLayer[2].mosaicEnabled = val & 0x4;
      bgLayer[3].mosaicEnabled = val & 0x8;
      mosaicSize = (val >> 4) + 1;
	  mosaicStartLine = snes->vPos + 1;
      break;
    }
    case 0x07:
    case 0x08:
    case 0x09:
    case 0x0a: {
      bgLayer[adr - 7].tilemapWider = val & 0x1;
      bgLayer[adr - 7].tilemapHigher = val & 0x2;
      bgLayer[adr - 7].tilemapAdr = (val & 0xfc) << 8;
      break;
    }
    case 0x0b: {
      bgLayer[0].tileAdr = (val & 0xf) << 12;
      bgLayer[1].tileAdr = (val & 0xf0) << 8;
      break;
    }
    case 0x0c: {
      bgLayer[2].tileAdr = (val & 0xf) << 12;
      bgLayer[3].tileAdr = (val & 0xf0) << 8;
      break;
    }
    case 0x0d: {
      m7matrix[6] = ((val << 8) | m7prev) & 0x1fff;
      m7prev = val;
      // fallthrough to normal layer BG-HOFS
    }
    case 0x0f:
    case 0x11:
    case 0x13: {
      bgLayer[(adr - 0xd) / 2].hScroll = ((val << 8) | (scrollPrev & 0xf8) | (scrollPrev2 & 0x7)) & 0x3ff;
	  scrollPrev = val;
      scrollPrev2 = val;
      break;
    }
    case 0x0e: {
      m7matrix[7] = ((val << 8) | m7prev) & 0x1fff;
      m7prev = val;
      // fallthrough to normal layer BG-VOFS
    }
    case 0x10:
    case 0x12:
    case 0x14: {
      bgLayer[(adr - 0xe) / 2].vScroll = ((val << 8) | scrollPrev) & 0x3ff;
      scrollPrev = val;
      break;
    }
    case 0x15: {
      if((val & 3) == 0) {
        vramIncrement = 1;
      } else if((val & 3) == 1) {
        vramIncrement = 32;
      } else {
        vramIncrement = 128;
      }
      vramRemapMode = (val & 0xc) >> 2;
      vramIncrementOnHigh = val & 0x80;
      break;
    }
    case 0x16: {
      vramPointer = (vramPointer & 0xff00) | val;
      vramReadBuffer = vram[ppu_getVramRemap() & 0x7fff];
      break;
    }
    case 0x17: {
      vramPointer = (vramPointer & 0x00ff) | (val << 8);
      vramReadBuffer = vram[ppu_getVramRemap() & 0x7fff];
      break;
    }
    case 0x18: {
      uint16_t vramAdr = ppu_getVramRemap();
	  if (forcedBlank || snes->inVblank || (snes->vramhack & 1)) { // TODO: also cgram and oam?
		  vram[vramAdr & 0x7fff] = (vram[vramAdr & 0x7fff] & 0xff00) | val;
	  }
      if(!vramIncrementOnHigh) vramPointer += vramIncrement;
      break;
    }
    case 0x19: {
      uint16_t vramAdr = ppu_getVramRemap();
	  if (forcedBlank || snes->inVblank || snes->vramhack & 1) { // DrvDips[0] & 1 == Allow invalid vram writes, some hack games need this
		  vram[vramAdr & 0x7fff] = (vram[vramAdr & 0x7fff] & 0x00ff) | (val << 8);
	  }
      if(vramIncrementOnHigh) vramPointer += vramIncrement;
      break;
    }
    case 0x1a: {
      m7largeField = val & 0x80;
      m7charFill = val & 0x40;
      m7yFlip = val & 0x2;
      m7xFlip = val & 0x1;
      break;
    }
    case 0x1b:
    case 0x1c:
    case 0x1d:
    case 0x1e: {
      m7matrix[adr - 0x1b] = (val << 8) | m7prev;
      m7prev = val;
      break;
    }
    case 0x1f:
    case 0x20: {
      m7matrix[adr - 0x1b] = ((val << 8) | m7prev) & 0x1fff;
      m7prev = val;
      break;
    }
    case 0x21: {
      cgramPointer = val;
      cgramSecondWrite = false;
      break;
    }
    case 0x22: {
      if(!cgramSecondWrite) {
        cgramBuffer = val;
      } else {
        cgram[cgramPointer++] = (val << 8) | cgramBuffer;
      }
      cgramSecondWrite = !cgramSecondWrite;
      break;
    }
    case 0x23:
    case 0x24:
    case 0x25: {
      windowLayer[(adr - 0x23) * 2].window1inversed = val & 0x1;
      windowLayer[(adr - 0x23) * 2].window1enabled = val & 0x2;
      windowLayer[(adr - 0x23) * 2].window2inversed = val & 0x4;
      windowLayer[(adr - 0x23) * 2].window2enabled = val & 0x8;
      windowLayer[(adr - 0x23) * 2 + 1].window1inversed = val & 0x10;
      windowLayer[(adr - 0x23) * 2 + 1].window1enabled = val & 0x20;
      windowLayer[(adr - 0x23) * 2 + 1].window2inversed = val & 0x40;
      windowLayer[(adr - 0x23) * 2 + 1].window2enabled = val & 0x80;
      break;
    }
    case 0x26: {
      window1left = val;
      break;
    }
    case 0x27: {
      window1right = val;
      break;
    }
    case 0x28: {
      window2left = val;
      break;
    }
    case 0x29: {
      window2right = val;
      break;
    }
    case 0x2a: {
      windowLayer[0].maskLogic = val & 0x3;
      windowLayer[1].maskLogic = (val >> 2) & 0x3;
      windowLayer[2].maskLogic = (val >> 4) & 0x3;
      windowLayer[3].maskLogic = (val >> 6) & 0x3;
      break;
    }
    case 0x2b: {
      windowLayer[4].maskLogic = val & 0x3;
      windowLayer[5].maskLogic = (val >> 2) & 0x3;
      break;
    }
    case 0x2c: {
      layer[0].mainScreenEnabled = val & 0x1;
      layer[1].mainScreenEnabled = val & 0x2;
      layer[2].mainScreenEnabled = val & 0x4;
      layer[3].mainScreenEnabled = val & 0x8;
      layer[4].mainScreenEnabled = val & 0x10;
      break;
    }
    case 0x2d: {
      layer[0].subScreenEnabled = val & 0x1;
      layer[1].subScreenEnabled = val & 0x2;
      layer[2].subScreenEnabled = val & 0x4;
      layer[3].subScreenEnabled = val & 0x8;
      layer[4].subScreenEnabled = val & 0x10;
      break;
    }
    case 0x2e: {
      layer[0].mainScreenWindowed = val & 0x1;
      layer[1].mainScreenWindowed = val & 0x2;
      layer[2].mainScreenWindowed = val & 0x4;
      layer[3].mainScreenWindowed = val & 0x8;
      layer[4].mainScreenWindowed = val & 0x10;
      break;
    }
    case 0x2f: {
      layer[0].subScreenWindowed = val & 0x1;
      layer[1].subScreenWindowed = val & 0x2;
      layer[2].subScreenWindowed = val & 0x4;
      layer[3].subScreenWindowed = val & 0x8;
      layer[4].subScreenWindowed = val & 0x10;
      break;
    }
    case 0x30: {
      directColor = val & 0x1;
      addSubscreen = val & 0x2;
      preventMathMode = (val & 0x30) >> 4;
      clipMode = (val & 0xc0) >> 6;
      break;
    }
    case 0x31: {
      subtractColor = val & 0x80;
      halfColor = val & 0x40;
//	  bprintf(0, _T("math enab: "));
      for(int i = 0; i < 6; i++) {
        mathEnabled[i] = val & (1 << i);
//		bprintf(0, _T("%02x  "), mathEnabled[i]);
	  }
//		  bprintf(0, _T("\n"));
      break;
    }
    case 0x32: {
      if(val & 0x80) fixedColorB = val & 0x1f;
      if(val & 0x40) fixedColorG = val & 0x1f;
      if(val & 0x20) fixedColorR = val & 0x1f;
      break;
    }
    case 0x33: {
      interlace = val & 0x1;
      objInterlace = val & 0x2;
      overscan = val & 0x4;
      pseudoHires = val & 0x8;
      m7extBg = val & 0x40;
      break;
    }
    default: {
      break;
    }
  }
}

void ppu_putPixels(uint8_t* pixels, int height) {
  for(int y = 0; y < (frameOverscan ? 239 : 224); y++) {
    int dest = y * 2;// + (frameOverscan ? 2 : 16);
    int y1 = y, y2 = y + 239;
    if(!frameInterlace) {
      y1 = y + (displayEvenFrame ? 0 : 239);
      y2 = y1;
	}
	if (dest + 1 >= height) continue;
    memcpy(pixels + ((dest + 0) * 2048), &pixelBuffer[y1 * 2048], 2048);
    memcpy(pixels + ((dest + 1) * 2048), &pixelBuffer[y2 * 2048], 2048);
  }
#if 0
  // we just don't show this, anyways -dink
  // clear top 2 lines, and following 14 and last 16 lines if not overscanning
  memset(pixels, 0, 2048 * 2);
  if(!frameOverscan) {
    memset(pixels + (2 * 2048), 0, 2048 * 14);
    memset(pixels + (464 * 2048), 0, 2048 * 16);
  }
#endif
}
