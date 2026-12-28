#include "adsp2100/adsp2100.h"
#include "adsp2100_intf.h"

//#define xlog(...)   fprintf(stdout, "dcs: " __VA_ARGS__); fflush(stdout)
#define xlog(...)

#define ENABLE_TRACE    0

#define ADDR_BITS       16
#define PAGE_SIZE       0x100
#define PAGE_SHIFT      8
#define PAGE_MASK       0xFF
#define PAGE_COUNT      (1 << (ADDR_BITS - PAGE_SHIFT))
#define PAGE_WADD       (PAGE_COUNT)
#define ADSP_MAXHANDLER ADSP2100_MAXHANDLER
#define PFN(x)          ((x >> PAGE_SHIFT) & 0xFF)

struct Adsp2100MemoryMap
{
    UINT8 *PrgMap[PAGE_COUNT * 2];
    UINT8 *DataMap[PAGE_COUNT * 2];

    pAdsp2100ReadLongHandler prgReadLong[ADSP_MAXHANDLER];
    pAdsp2100WriteLongHandler prgWriteLong[ADSP_MAXHANDLER];
    pAdsp2100ReadWordHandler dataReadWord[ADSP_MAXHANDLER];
    pAdsp2100WriteWordHandler dataWriteWord[ADSP_MAXHANDLER];

    pAdsp2100RxCallback pRxCallback;
    pAdsp2100TxCallback pTxCallback;
    pAdsp2100TimerCallback pTimerCallback;
};

#define ADSP_MAXCPU     4

// all of the functions work on the open cpu, Adsp2100Init() and Adsp2181Init() leave cpu 0 open
static Adsp2100MemoryMap *pMaps[ADSP_MAXCPU];
static adsp2100_state *pStates[ADSP_MAXCPU];
static int nActiveCPU = -1;

static Adsp2100MemoryMap *pMemMap;
UINT8 **adsp21xx_prg_map = NULL;
UINT8 **adsp21xx_data_map = NULL;
static adsp2100_state *pADSP;

#if ENABLE_TRACE
static FILE *pTrace;
#endif

static unsigned short DefReadWord(unsigned int a) { xlog("DefReadWord %x\n", a); return 0; }
static unsigned int DefReadLong(unsigned int a) { xlog("DefReadLong %x\n", a); return 0; }

static void DefWriteWord(unsigned int a, unsigned short value) { xlog("DefWriteWord %x - %x\n", a, value);  }
static void DefWriteLong(unsigned int a, unsigned int value) { xlog("DefWriteLog %x - %x\n", a, value); }

static void ResetMemoryMap()
{
    for (int page = 0; page < PAGE_COUNT; page++) {
        pMemMap->PrgMap[page] = (unsigned char*) 0;
        pMemMap->PrgMap[PAGE_WADD + page] = (unsigned char*) 0;
        pMemMap->DataMap[page] = (unsigned char*) 0;
        pMemMap->DataMap[PAGE_WADD + page] = (unsigned char*) 0;

    }

    for (int i = 0; i < ADSP_MAXHANDLER; i++) {
        pMemMap->prgReadLong[i] = DefReadLong;
        pMemMap->prgWriteLong[i] = DefWriteLong;

        pMemMap->dataWriteWord[i] = DefWriteWord;
        pMemMap->dataReadWord[i] = DefReadWord;
    }
}

static int RxCallback(adsp2100_state *adsp, int port)
{
    if (pMemMap->pRxCallback)
        return pMemMap->pRxCallback(port);
    return 0;
}

static void TxCallback(adsp2100_state *adsp, int port, int data)
{
    if (pMemMap->pTxCallback)
        pMemMap->pTxCallback(port, data);
}

static void TimerCallback(adsp2100_state *adsp, int enable)
{
    if (pMemMap->pTimerCallback)
        pMemMap->pTimerCallback(enable);
}


void Adsp2100Open(int nCpu)
{
    nActiveCPU = nCpu;
    pMemMap = pMaps[nCpu];
    pADSP = pStates[nCpu];
    adsp21xx_prg_map = pMemMap->PrgMap;
    adsp21xx_data_map = pMemMap->DataMap;
}

int Adsp2100GetActive()
{
    return nActiveCPU;
}

int Adsp2100InitCPU(int nCpu, int nChipType)
{
    pMaps[nCpu] = new Adsp2100MemoryMap;
    pStates[nCpu] = (adsp2100_state*) BurnMalloc(sizeof(adsp2100_state));
    Adsp2100Open(nCpu);
    ResetMemoryMap();
    if (nChipType == CHIP_TYPE_ADSP2181) {
        adsp2181_init(pADSP, NULL);
        pADSP->pmovlay = pADSP->dmovlay = 0;
        pADSP->bdma_latch = 0;
    } else {
        adsp2105_init(pADSP, NULL);
        pADSP->chip_type = nChipType;
    }
    pADSP->idle_until_irq = 1;
    pADSP->sport_rx_callback = RxCallback;
    pADSP->sport_tx_callback = TxCallback;
    pADSP->timer_fired = TimerCallback;

    pMemMap->pTimerCallback = NULL;
    pMemMap->pTxCallback = NULL;
    pMemMap->pRxCallback = NULL;

#if ENABLE_TRACE
    pTrace = fopen("adsp21xx.txt", "w");
#endif
    return 0;
}

int Adsp2100Init()
{
    Adsp2100InitCPU(0, CHIP_TYPE_ADSP2105);
    pADSP->idle_until_irq = 0; // the dcs boards were tuned without it
    return 0;
}

// the ADSP-2181 (I/O space, overlays and BDMA interrupt as used by the Acclaim RAX board)
extern UINT16 (*adsp21xx_io_read)(UINT32 addr);
extern void (*adsp21xx_io_write)(UINT32 addr, UINT16 data);
extern void (*adsp21xx_dmovlay_cb)(INT32 data);

int Adsp2181Init()
{
    Adsp2100InitCPU(0, CHIP_TYPE_ADSP2181);
    pADSP->idle_until_irq = 0;
    return 0;
}

void Adsp2100SetIOHandlers(UINT16 (*read)(UINT32 addr), void (*write)(UINT32 addr, UINT16 data))
{
    adsp21xx_io_read = read;
    adsp21xx_io_write = write;
}

void Adsp2100SetDmovlayCallback(void (*cb)(INT32 data))
{
    adsp21xx_dmovlay_cb = cb;
}

int Adsp2100Exit()
{
    adsp21xx_io_read = NULL;
    adsp21xx_io_write = NULL;
    adsp21xx_dmovlay_cb = NULL;

    for (int i = 0; i < ADSP_MAXCPU; i++) {
        if (pStates[i] == NULL) continue;
        adsp21xx_exit(pStates[i]);
        BurnFree(pStates[i]);
        delete pMaps[i];
        pMaps[i] = NULL;
    }
    pADSP = NULL;
    pMemMap = NULL;
    nActiveCPU = -1;
    adsp21xx_prg_map = NULL;
    adsp21xx_data_map = NULL;
#if ENABLE_TRACE
    fclose(pTrace);
#endif
    return 0;
}

void Adsp2100Reset()
{
    adsp21xx_reset(pADSP);
}

int Adsp2100Run(int cycles)
{
    return adsp21xx_execute(pADSP, cycles);
}

int Adsp2100TotalCycles()
{
	return adsp21xx_total_cycles(pADSP);
}

void Adsp2100NewFrame()
{
	adsp21xx_new_frame(pADSP);
}

void Adsp2100RunEnd()
{
	adsp21xx_stop_execute(pADSP);
}

// advances the cycle counter without executing anything
int Adsp2100Idle(int cycles)
{
	pADSP->total_cycles += cycles;
	return cycles;
}

void Adsp2100Scan(INT32 nAction)
{
	for (int i = 0; i < ADSP_MAXCPU; i++) {
		if (pStates[i]) adsp21xx_scan(pStates[i], nAction);
	}
}

void Adsp2100SetRxCallback(pAdsp2100RxCallback cb)
{
    pMemMap->pRxCallback = cb;
}

void Adsp2100SetTxCallback(pAdsp2100TxCallback cb)
{
    pMemMap->pTxCallback = cb;
}

void Adsp2100SetTimerCallback(pAdsp2100TimerCallback cb)
{
    pMemMap->pTimerCallback = cb;
}

void Adsp2100SetIRQCallback(int (*cb)(int))
{
    if (pADSP)
        pADSP->irq_callback = cb;
}

void Adsp2100SetIRQLine(int line, int state)
{
	if (line == ADSP2181_BDMA) {
		// (an internal pulse: only latched)
		if (state != CPU_IRQSTATUS_NONE) pADSP->bdma_latch = 1;
		return;
	}

	switch (state) {
		case CPU_IRQSTATUS_AUTO:
		case CPU_IRQSTATUS_HOLD:
			adsp21xx_set_irq_line(pADSP, line, CPU_IRQSTATUS_ACK);
			adsp21xx_set_irq_line(pADSP, line, CPU_IRQSTATUS_NONE);
			break;
		default:
			adsp21xx_set_irq_line(pADSP, line, state);
			break;
	}
}


int Adsp2100LoadBootROM(void *src, void *dst)
{
    adsp2105_load_boot_data((UINT8*)src, (UINT32*)dst);
    return 0;
}

int Adsp2100MapMemory(unsigned char* pMemory, unsigned int nStart, unsigned int nEnd, int nType)
{
    const int maxPages = (PFN(nEnd) - PFN(nStart)) + 1;

    int page = PFN(nStart);
    for (int i = 0; i < maxPages; i++, page++) {

        if (nType & MAP_READ)
            pMemMap->PrgMap[page] = pMemory + (PAGE_SIZE * 4 * i);

        if (nType & MAP_WRITE)
            pMemMap->PrgMap[PAGE_WADD + page] = pMemory + (PAGE_SIZE * 4 * i);
    }
    return 0;
}


int Adsp2100MapHandler(uintptr_t nHandler, unsigned int nStart, unsigned int nEnd, int nType)
{
    const int maxPages = (PFN(nEnd) - PFN(nStart)) + 1;

    int page = PFN(nStart);
    for (int i = 0; i < maxPages; i++, page++) {

        if (nType & MAP_READ)
            pMemMap->PrgMap[page] = (UINT8*) nHandler;

        if (nType & MAP_WRITE)
            pMemMap->PrgMap[PAGE_WADD + page] = (UINT8*) nHandler;
    }
    return 0;
}



int Adsp2100MapData(unsigned char* pMemory, unsigned int nStart, unsigned int nEnd, int nType)
{
    const int maxPages = (PFN(nEnd) - PFN(nStart)) + 1;

    int page = PFN(nStart);
    for (int i = 0; i < maxPages; i++, page++) {

        if (nType & MAP_READ)
            pMemMap->DataMap[page] = pMemory + (PAGE_SIZE * 2 * i);

        if (nType & MAP_WRITE)
            pMemMap->DataMap[PAGE_WADD + page] = pMemory + (PAGE_SIZE * 2 * i);
    }
    return 0;
}


int Adsp2100MapDataHandler(uintptr_t nHandler, unsigned int nStart, unsigned int nEnd, int nType)
{
    const int maxPages = (PFN(nEnd) - PFN(nStart)) + 1;

    int page = PFN(nStart);
    for (int i = 0; i < maxPages; i++, page++) {

        if (nType & MAP_READ)
            pMemMap->DataMap[page] = (UINT8*) nHandler;

        if (nType & MAP_WRITE)
            pMemMap->DataMap[PAGE_WADD + page] = (UINT8*) nHandler;
    }
    return 0;
}

// -------------------------------------------------------------------
// Program address space
// -------------------------------------------------------------------
int Adsp2100SetReadLongHandler(int i, pAdsp2100ReadLongHandler pHandler)
{
    if (i >= ADSP_MAXHANDLER)
        return 1;
    pMemMap->prgReadLong[i] = pHandler;
    return 0;
}

int Adsp2100SetWriteLongHandler(int i, pAdsp2100WriteLongHandler pHandler)
{
    if (i >= ADSP_MAXHANDLER)
        return 1;
    pMemMap->prgWriteLong[i] = pHandler;
    return 0;
}

// -------------------------------------------------------------------
// Data address space
// -------------------------------------------------------------------

int Adsp2100SetReadDataWordHandler(int i, pAdsp2100ReadWordHandler pHandler)
{
    if (i >= ADSP_MAXHANDLER)
        return 1;
    pMemMap->dataReadWord[i] = pHandler;
    return 0;
}

int Adsp2100SetWriteDataWordHandler(int i, pAdsp2100WriteWordHandler pHandler)
{
    if (i >= ADSP_MAXHANDLER)
        return 1;
    pMemMap->dataWriteWord[i] = pHandler;
    return 0;
}

// ============================================================================
//                       MEMORY ACCESSORS
// ============================================================================

// adr is a word address: program pages hold 0x100 32-bit words, data pages 0x100 16-bit words
template<typename T>
inline T fast_read(uint8_t *ptr, unsigned adr) {
    return *((T*)  ((uint8_t*) ptr + (adr & PAGE_MASK) * sizeof(T)));
}

template<typename T>
inline void fast_write(uint8_t *xptr, unsigned adr, T value) {
    T *ptr = ((T*)  ((uint8_t*) xptr + (adr & PAGE_MASK) * sizeof(T)));
    *ptr = value;
}

UINT16 adsp21xx_data_read_word_16le(UINT32 address)
{
//    address &= 0xFFFF;
    address >>= 1;
    address &= 0x3FFF;

    UINT8 *pr = pMemMap->DataMap[PFN(address)];
    if ((uintptr_t)pr >= ADSP_MAXHANDLER) {
        return BURN_ENDIAN_SWAP_INT16(fast_read<uint16_t>(pr, address));
    }
    return pMemMap->dataReadWord[(uintptr_t)pr](address);
}

void adsp21xx_data_write_word_16le(UINT32 address, UINT16 data)
{
//    address &= 0xFFFF;
    address >>= 1;
    address &= 0x3FFF;

    UINT8 *pr = pMemMap->DataMap[PAGE_WADD + PFN(address)];
    if ((uintptr_t)pr >= ADSP_MAXHANDLER) {
        fast_write<uint16_t>(pr, address, BURN_ENDIAN_SWAP_INT16(data));
        return;
    }
    pMemMap->dataWriteWord[(uintptr_t)pr](address, data);
}

//static UINT32 last_pc = 0xFFFFFFFF;
extern int adsp21xx_dasm(char *buffer, UINT8 *oprom);
UINT32 adsp21xx_read_dword_32le(UINT32 address)
{
//    address &= 0xFFFF;
    address >>= 2;
    address &= 0x3FFF;

    UINT32 value = 0;

    UINT8 *pr = pMemMap->PrgMap[PFN(address)];
    if ((uintptr_t)pr >= ADSP_MAXHANDLER) {
        value = fast_read<uint32_t>(pr, address);	// program memory holds native 32-bit words
    } else
        value = pMemMap->prgReadLong[(uintptr_t)pr](address);
#if ENABLE_TRACE
    if (last_pc != pADSP->pc) {
        char buffer[1024];
        adsp21xx_dasm(buffer, (UINT8*)&value);
        fprintf(pTrace, "%04X: %s\n", address>>2, buffer);
        last_pc = pADSP->pc;
    }
#endif
    return value;
}

void adsp21xx_write_dword_32le(UINT32 address, UINT32 data)
{
//    address &= 0xFFFF;
    address >>= 2;
    address &= 0x3FFF;

    UINT8 *pr = pMemMap->PrgMap[PAGE_WADD + PFN(address)];
    if ((uintptr_t)pr >= ADSP_MAXHANDLER) {
        fast_write<uint32_t>(pr, address, data);
        return;
    }
    pMemMap->prgWriteLong[(uintptr_t)pr](address, data);
}


adsp2100_state *Adsp2100GetState()
{
    return pADSP;
}

