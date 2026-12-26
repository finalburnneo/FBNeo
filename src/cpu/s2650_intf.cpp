#include "burnint.h"
#include "s2650_intf.h"

#define ADDRESS_MAX	0x8000
#define ADDRESS_MASK	0x7fff
#define PAGE		0x0100
#define PAGE_MASK	0x00ff

#define READ		0
#define WRITE		1
#define FETCH		2

UINT8 s2650Initted[MAX_S2650];

struct s2650_handler
{
	UINT8 (*s2650Read)(UINT16 address);
	void (*s2650Write)(UINT16 address, UINT8 data);

	UINT8 (*s2650ReadPort)(UINT16 port);
	void (*s2650WritePort)(UINT16 port, UINT8 data);
	
	UINT8 *mem[3][ADDRESS_MAX / PAGE];
};

struct s2650_handler sHandler[MAX_S2650];
struct s2650_handler *sPointer;

s2650irqcallback s2650_irqcallback[MAX_S2650];

extern void s2650_open(INT32 num);
extern void s2650_close();
extern void s2650_init(INT32 num);
extern void s2650_exit();
extern void s2650_reset(void);
extern INT32 s2650_get_pc(INT32 num);

cpu_core_config s2650Config =
{
	"s2650",
	s2650CPUPush, //s2650Open,
	s2650CPUPop, //s2650Close,
	s2650ReadCheat,
	s2650WriteROM, 
	s2650GetActive,
	s2650TotalCycles,
	s2650NewFrame,
	s2650Idle,
	s2650SetIRQLine,
	s2650Run,
	s2650RunEnd,
	s2650Reset,
	s2650Scan,
	s2650Exit,
	0x8000,
	0
};

void s2650MapMemory(UINT8 *ptr, INT32 nStart, INT32 nEnd, INT32 nType)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650MapMemory called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650MapMemory called when no CPU open\n"));
#endif

	nStart &= ADDRESS_MASK;
	nEnd   &= ADDRESS_MASK;

	for (INT32 i = nStart / PAGE; i < (nEnd / PAGE) + 1; i++)
	{
		if (nType & (1 <<  READ)) sPointer->mem[ READ][i] = ptr ? (ptr + ((i * PAGE) - nStart)) : NULL;
		if (nType & (1 << WRITE)) sPointer->mem[WRITE][i] = ptr ? (ptr + ((i * PAGE) - nStart)) : NULL;
		if (nType & (1 << FETCH)) sPointer->mem[FETCH][i] = ptr ? (ptr + ((i * PAGE) - nStart)) : NULL;
	}
}

void s2650UnmapMemory(INT32 nStart, INT32 nEnd, INT32 nType)
{
	s2650MapMemory(NULL, nStart, nEnd, nType);
}

void s2650SetWriteHandler(void (*write)(UINT16, UINT8))
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetWriteHandler called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650SetWriteHandler called when no CPU open\n"));
#endif

	sPointer->s2650Write = write;
}

void s2650SetReadHandler(UINT8 (*read)(UINT16))
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetReadHandler called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650SetReadHandler called when no CPU open\n"));
#endif

	sPointer->s2650Read = read;
}

void s2650SetOutHandler(void (*write)(UINT16, UINT8))
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetOutHandler called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650SetOutHandler called when no CPU open\n"));
#endif

	sPointer->s2650WritePort = write;
}

void s2650SetInHandler(UINT8 (*read)(UINT16))
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetInHandler called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650SetInHandler called when no CPU open\n"));
#endif

	sPointer->s2650ReadPort = read;
}

void s2650Write(UINT16 address, UINT8 data)
{
	address &= ADDRESS_MASK;

	if (sPointer->mem[WRITE][address / PAGE] != NULL) {
		sPointer->mem[WRITE][address / PAGE][address & PAGE_MASK] = data;
		return;
	}

	if (sPointer->s2650Write != NULL) {
		sPointer->s2650Write(address, data);
		return;
	}

	return;
}

UINT8 s2650Read(UINT16 address)
{
	address &= ADDRESS_MASK;

	if (sPointer->mem[READ][address / PAGE] != NULL) {
		return sPointer->mem[READ][address / PAGE][address & PAGE_MASK];
	}

	if (sPointer->s2650Read != NULL) {
		return sPointer->s2650Read(address);
	}

	return 0;
}

UINT8 s2650Fetch(UINT16 address)
{
	address &= ADDRESS_MASK;

	if (sPointer->mem[FETCH][address / PAGE] != NULL) {
		return sPointer->mem[FETCH][address / PAGE][address & PAGE_MASK];
	}

	return s2650Read(address);
}

void s2650WritePort(UINT16 port, UINT8 data)
{
	if (sPointer->s2650WritePort != NULL) {
		sPointer->s2650WritePort(port, data);
		return;
	}

	return;
}

UINT8 s2650ReadPort(UINT16 port)
{
	if (sPointer->s2650ReadPort != NULL) {
		return sPointer->s2650ReadPort(port);
	}

	return 0;
}

void s2650WriteROM(UINT32 address, UINT8 data)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650WriteRom called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650WriteRom called when no CPU open\n"));
#endif

	address &= ADDRESS_MASK;

	if (sPointer->mem[READ][address / PAGE] != NULL) {
		sPointer->mem[READ][address / PAGE][address & PAGE_MASK] = data;
	}

	if (sPointer->mem[WRITE][address / PAGE] != NULL) {
		sPointer->mem[WRITE][address / PAGE][address & PAGE_MASK] = data;
	}

	if (sPointer->mem[FETCH][address / PAGE] != NULL) {
		sPointer->mem[FETCH][address / PAGE][address & PAGE_MASK] = data;
	}

	if (sPointer->s2650Write != NULL) {
		sPointer->s2650Write(address, data);
		return;
	}

	return;
}

void s2650SetIrqCallback(INT32 (*irqcallback)(INT32))
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetIrqCallback called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650SetIrqCallback called when no CPU open\n"));
#endif

	s2650_irqcallback[nActiveS2650] = irqcallback;
}

UINT8 s2650ReadCheat(UINT32 a)
{
	return s2650Read(a);
}

// cpu push / pop, for doing things to a cpu while another one is (or none are) open
struct s2650pstack {
	INT32 nHostCPU;
	INT32 nPushedCPU;
};

#define MAX_PSTACK	10

static s2650pstack pstack[MAX_PSTACK];
static INT32 pstacknum = 0;

void s2650CPUPush(INT32 num)
{
	if (pstacknum >= MAX_PSTACK) {
		bprintf(PRINT_ERROR, _T("s2650CPUPush(): out of stack!  Possible infinite recursion?  Crash pending..\n"));
	}

	s2650pstack *p = &pstack[pstacknum++];

	p->nPushedCPU = num;
	p->nHostCPU = s2650GetActive();

	if (p->nHostCPU != p->nPushedCPU) {
		if (p->nHostCPU != -1) s2650Close();
		s2650Open(p->nPushedCPU);
	}
}

void s2650CPUPop()
{
	s2650pstack *p = &pstack[--pstacknum];

	if (p->nHostCPU != p->nPushedCPU) {
		s2650Close();
		if (p->nHostCPU != -1) s2650Open(p->nHostCPU);
	}
}

void s2650Init(INT32 num)
{
	if (num < 0 || num >= MAX_S2650) {
		bprintf(PRINT_ERROR, _T("s2650Init called with invalid index %x\n"), num);
		return;
	}

	if (!DebugCPU_S2650Initted) { // first one
		memset (s2650Initted, 0, sizeof(s2650Initted));
		nActiveS2650 = -1;
		pstacknum = 0;
	}

	DebugCPU_S2650Initted = 1;

	memset (&sHandler[num], 0, sizeof(s2650_handler));
	s2650_irqcallback[num] = NULL;
	s2650_init(num);

	s2650Initted[num] = 1;

	CpuCheatRegister(num, &s2650Config);
}

void s2650Exit()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650Exit called without init\n"));
#endif

	if (!DebugCPU_S2650Initted) return;

	memset (sHandler, 0, sizeof(sHandler));
	memset (s2650_irqcallback, 0, sizeof(s2650_irqcallback));
	memset (s2650Initted, 0, sizeof(s2650Initted));
	s2650_exit();

	nActiveS2650 = -1;
	pstacknum = 0;

	DebugCPU_S2650Initted = 0;
}

void s2650Open(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650Open called without init\n"));
	if (num < 0 || num >= MAX_S2650) bprintf(PRINT_ERROR, _T("s2650Open called with invalid index %x\n"), num);
	else if (!s2650Initted[num]) bprintf(PRINT_ERROR, _T("s2650Open called for uninitialized cpu %x\n"), num);
	if (nActiveS2650 != -1) bprintf(PRINT_ERROR, _T("s2650Open called when CPU already open with index %x\n"), num);
#endif

	sPointer = &sHandler[num];
	s2650_open(num);
}

void s2650Close()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650Close called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650Close called when no CPU open\n"));
#endif

	s2650_close();
}

UINT32 s2650GetPC(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650GetPC called without init\n"));
	if (nActiveS2650 == -1 && num < 0) bprintf(PRINT_ERROR, _T("s2650GetPC called when no CPU open\n"));
#endif

	return s2650_get_pc(num);
}

INT32 s2650GetActive()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650GetActive called without init\n"));
#endif

	return nActiveS2650;
}

void s2650Reset()
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650Reset called without init\n"));
	if (nActiveS2650 == -1) bprintf(PRINT_ERROR, _T("s2650Reset called when no CPU open\n"));
#endif

	s2650_reset();
}

// versions of the above (and those in s2650.cpp) which work on any cpu, open or not
void s2650Reset(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650Reset called without init\n"));
#endif

	s2650CPUPush(num);

	s2650Reset();

	s2650CPUPop();
}

INT32 s2650Run(INT32 num, INT32 cycles)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650Run called without init\n"));
#endif

	s2650CPUPush(num);

	INT32 nRet = s2650Run(cycles);

	s2650CPUPop();

	return nRet;
}

void s2650RunEnd(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650RunEnd called without init\n"));
#endif

	s2650CPUPush(num);

	s2650RunEnd();

	s2650CPUPop();
}

INT32 s2650Idle(INT32 num, INT32 cycles)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650Idle called without init\n"));
#endif

	s2650CPUPush(num);

	INT32 nRet = s2650Idle(cycles);

	s2650CPUPop();

	return nRet;
}

INT32 s2650TotalCycles(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650TotalCycles called without init\n"));
#endif

	s2650CPUPush(num);

	INT32 nRet = s2650TotalCycles();

	s2650CPUPop();

	return nRet;
}

void s2650SetIRQLine(INT32 num, INT32 irqline, INT32 state)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetIRQLine called without init\n"));
#endif

	s2650CPUPush(num);

	s2650SetIRQLine(irqline, state);

	s2650CPUPop();
}

INT32 s2650GetFlag(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650GetFlag called without init\n"));
#endif

	s2650CPUPush(num);

	INT32 nRet = s2650GetFlag();

	s2650CPUPop();

	return nRet;
}

void s2650SetRESETLine(INT32 num, INT32 status)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetRESETLine called without init\n"));
#endif

	s2650CPUPush(num);

	s2650SetRESETLine(status);

	s2650CPUPop();
}

INT32 s2650GetRESETLine(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650GetRESETLine called without init\n"));
#endif

	s2650CPUPush(num);

	INT32 nRet = s2650GetRESETLine();

	s2650CPUPop();

	return nRet;
}

void s2650SetHALT(INT32 num, INT32 status)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650SetHALT called without init\n"));
#endif

	s2650CPUPush(num);

	s2650SetHALT(status);

	s2650CPUPop();
}

INT32 s2650GetHALT(INT32 num)
{
#if defined FBNEO_DEBUG
	if (!DebugCPU_S2650Initted) bprintf(PRINT_ERROR, _T("s2650GetHALT called without init\n"));
#endif

	s2650CPUPush(num);

	INT32 nRet = s2650GetHALT();

	s2650CPUPop();

	return nRet;
}
