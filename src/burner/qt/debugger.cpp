#include <QDialog>
#include <QTextEdit>
#include <QLineEdit>
#include <QComboBox>
#include <QPushButton>
#include <QLabel>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QEventLoop>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QScreen>
#include <QWindow>
#include <QStringList>

#include "burner.h"
#include "scrn_qt.h"

#include <strings.h>

#if defined (FBNEO_DEBUG)

#include "m68000_intf.h"
#include "m68000_debug.h"

extern UINT8 DebugCPU_SekInitted;

struct DbgM68000State {
	unsigned int a[8]; unsigned int d[8];
	unsigned int pc;
	unsigned int sr;
	unsigned int sp; unsigned int usp; unsigned int isp; unsigned int msp;
	unsigned int vbr;
	unsigned int sfc; unsigned int dfc;
	unsigned int cacr; unsigned int caar;

	unsigned int irq;
};

static DbgM68000State curr_m68000, prev_m68000;

static QDialog* pDbgDlg = NULL;
static QTextEdit* pDisassWindow = NULL;
static QTextEdit* pMemdumpWindow = NULL;
static QTextEdit* pCpuInfoWindow = NULL;
static QTextEdit* pFeedbackWindow = NULL;
static QComboBox* pDisassAreaBox = NULL;
static QComboBox* pDisassAttribBox = NULL;
static QComboBox* pMemdumpAreaBox = NULL;
static QComboBox* pMemdumpAttribBox = NULL;
static QLineEdit* pCommandLine = NULL;
static QPushButton* pGoButton = NULL;
static QPushButton* pStepFrameButton = NULL;
static QPushButton* pStepButton = NULL;
static QPushButton* pStepIntoButton = NULL;
static QPushButton* pSkipButton = NULL;
static QEventLoop* pBreakpointLoop = NULL;
static QWidget* pActiveWindow = NULL;
static QStringList FeedbackLines;

static bool bLargeWindow;
static bool bOldPause;
static bool bBreakpointHit;

static int nDisassCPUType;
static unsigned int nDisassAddress[16];
static int nDisassArea;
static int nDisassAttrib;

static int nMemdumpAddress;
static int nMemdumpArea;
static int nMemdumpAttrib;

static int nDbgMemoryAreaCount;
static int nDbgCurrentMemoryArea;
static struct BurnArea* DbgMemoryAreaInfo = NULL;

class DbgSekOpen
{
public:
	DbgSekOpen() : bOpened(nSekActive == -1) { if (bOpened) SekOpen(0); }
	~DbgSekOpen() { if (bOpened) SekClose(); }
private:
	bool bOpened;
};

static int PageSize()
{
	return bLargeWindow ? 16 : 12;
}

static QString Span(const char* pszColour, const QString& szText)
{
	return QStringLiteral("<span style=\"color:%1\">%2</span>").arg(QLatin1String(pszColour), szText);
}

static QString SpanBg(const char* pszColour, const char* pszBackground, const QString& szText)
{
	return QStringLiteral("<span style=\"color:%1;background-color:%2\">%3</span>").arg(QLatin1String(pszColour), QLatin1String(pszBackground), szText);
}

static void SetPre(QTextEdit* pWindow, const QString& szHtml)
{
	pWindow->setHtml(QStringLiteral("<pre style=\"margin:0;font-family:monospace\">") + szHtml + QStringLiteral("</pre>"));
}

static unsigned int DbgFetchByte(unsigned int nAddress) { return SekFetchByte(nAddress); }
static unsigned int DbgFetchWord(unsigned int nAddress) { return SekFetchWord(nAddress); }
static unsigned int DbgFetchLong(unsigned int nAddress) { return SekFetchLong(nAddress); }

static unsigned int DbgFetchByteArea(unsigned int nAddress)
{
	if (nAddress < DbgMemoryAreaInfo[nDisassArea].nLen) {
		return ((unsigned char*)(DbgMemoryAreaInfo[nDisassArea].Data))[nAddress ^ nDisassAttrib];
	}

	return 0;
}
static unsigned int DbgFetchWordArea(unsigned int nAddress)
{
	return (DbgFetchByteArea(nAddress) << 8) | DbgFetchByteArea(nAddress + 1);
}
static unsigned int DbgFetchLongArea(unsigned int nAddress)
{
	return (DbgFetchWordArea(nAddress) << 16) | DbgFetchWordArea(nAddress + 2);
}

static void InitFeedback()
{
	FeedbackLines.clear();
	FeedbackLines.append(Span("#ff0000", QStringLiteral("Welcome to the FinalBurn Neo debugger.")));
	SetPre(pFeedbackWindow, FeedbackLines.join(QLatin1Char('\n')));
}

static void AddFeedback(const char* pszColour, const QString& szText)
{
	FeedbackLines.prepend(Span(pszColour, szText.toHtmlEscaped()));
	while (FeedbackLines.size() > 18) {
		FeedbackLines.removeLast();
	}
	SetPre(pFeedbackWindow, FeedbackLines.join(QLatin1Char('\n')));
}

static unsigned int trace_pc, trace_size, trace_max;

static void TraceBackDo(unsigned int start_pc, unsigned int trace_level, int cpu_type)
{
	unsigned int pc;
	unsigned int trace;

	for (unsigned int size = (cpu_type == M68K_CPU_TYPE_68000) ? 10 : 30; size != 0 ; size -= 2) {
		pc = start_pc;
		trace = trace_level;

		if (size > pc) {
			break;
		}

		if (m68k_is_valid_instruction(SekFetchWord(pc - size), cpu_type) != 0) {
			char buf[100] = "";

			if (m68k_disassemble(buf, pc - size, cpu_type) == size) {
				pc -= size;
				trace++;

				if (trace_size < trace) {
					trace_size = trace;
					trace_pc = pc;
				}

				if (trace < trace_max) {
					TraceBackDo(pc, trace, cpu_type);
				}
			}
		}
	}
}

static unsigned int TraceBack(unsigned int nStartAddress, unsigned int nTotalInstructions, int nCPU)
{
	unsigned int pc = nStartAddress;
	unsigned int trace = nTotalInstructions;

	if (nStartAddress == 0 || nTotalInstructions == 0) {
		return 0;
	}

	while (m68k_is_valid_instruction(SekFetchWord(pc), nCPU) == 0 && (pc - nStartAddress) < ((nCPU == M68K_CPU_TYPE_68000) ? 10u : 30u) - 2) {
		pc += 2;
	}

	do {
		trace_size = 0;
		trace_pc = pc;
		trace_max = trace + 4;

		TraceBackDo(pc, 0, nCPU);

		pc -= 2;

	} while (trace_size == 0 && pc >= nStartAddress);

	pc = trace_pc;

	while (trace_size > trace) {
		char buf[100] = "";
		pc += m68k_disassemble(buf, pc, nCPU);
		trace++;
	}

	if (trace_size == 0) {
		return nTotalInstructions * 2 < nStartAddress ? nStartAddress - nTotalInstructions * 2 : 0;
	}

	return pc;
}

static int CreateDisassFile(const char* pszFilename, unsigned int start, unsigned int end, int nCPU)
{
	unsigned int size;
	unsigned int pc = start;
	FILE* fp = fopen(pszFilename, "wt");

	if (fp == NULL) {
		return 1;
	}

	while (pc <= end) {
		char buf[100] = "";
		unsigned int j;

		if (pc > 0x00FFFFFE) {
			break;
		}

		size = m68k_disassemble(buf, pc, nCPU);

		fprintf(fp, "%06x ", pc);

		if (nCPU == M68K_CPU_TYPE_68000) {
			for (j = 10; j > size; j -= 2) {
				fprintf(fp, "     ");
			}
			for (j =  0; j < size; j += 2) {
				fprintf(fp, "%04x ", SekFetchWord(pc + j));
			}
		} else {
			if (size > 20) {
				for (j =  0; j < 18; j += 2) {
					fprintf(fp, "%04x ", SekFetchWord(pc + j));
				}
				fprintf(fp, "...  ");
			} else {
				for (j = 20; j > size; j -= 2) {
					fprintf(fp, "     ");
				}
				for (j =  0; j < size; j += 2) {
					fprintf(fp, "%04x ", SekFetchWord(pc + j));
				}
			}
		}

		fprintf(fp, "%s\n", buf);

		pc += size;
	}

	fclose(fp);

	return 0;
}

static void CreateDisass(unsigned int nAddress, int nCPU)
{
	static const char* DisassColour[] = { "#000000", "#606060", "#ff0000", "#ff6060", "#e0e0e0" };
	const int nPageSize = PageSize();
	QString szHtml;
	unsigned int pc = nAddress, nSize;

	for (int i = 0; i < nPageSize; i++) {
		char buf[100] = "";
		unsigned int j;
		unsigned int nCol;

		if (pc > 0x00FFFFFE) {
			do {
				nDisassAddress[i++] = 0x00FFFFFE;
			} while (i < nPageSize);
			break;
		}

		nDisassAddress[i] = pc;

		nSize = m68k_disassemble(buf, pc, nCPU);
		nCol = (pc == SekDbgGetRegister(SEK_REG_PC)) ? 2 : 0;

		if (i) {
			szHtml += QLatin1Char('\n');
		}
		szHtml += Span(DisassColour[nCol], QString::asprintf("%06x  ", pc));

		if (bLargeWindow) {
			QString szWords;
			if (nCPU == M68K_CPU_TYPE_68000) {
				QString szFill;
				for (j = 10; j > nSize; j -= 2) {
					szFill += QStringLiteral(" --  ");
				}
				for (j =  0; j < nSize; j += 2) {
					szWords += QString::asprintf("%04x ", SekFetchWord(pc + j));
				}
				szHtml += Span(DisassColour[4], szFill) + Span(DisassColour[nCol + 1], szWords);
			} else {
				if (nSize > 12) {
					for (j =  0; j < 10; j += 2) {
						szWords += QString::asprintf("%04x ", SekFetchWord(pc + j));
					}
					szHtml += Span(DisassColour[nCol + 1], szWords + QStringLiteral("...  "));
				} else {
					QString szFill;
					for (j = 12; j > nSize; j -= 2) {
						szFill += QStringLiteral(" --  ");
					}
					for (j =  0; j < nSize; j += 2) {
						szWords += QString::asprintf("%04x ", SekFetchWord(pc + j));
					}
					szHtml += Span(DisassColour[4], szFill) + Span(DisassColour[nCol + 1], szWords);
				}
			}
			szHtml += QStringLiteral(" ");
		}

		if (nCol == 0) {
			if (m68k_is_valid_instruction(SekFetchWord(pc), nCPU) == 0) {
				nCol++;
			}
		}
		szHtml += Span(DisassColour[nCol], QString::fromLatin1(buf).toHtmlEscaped());

		pc += nSize;
	}

	SetPre(pDisassWindow, szHtml);
}

static unsigned int DbgReadByteArea(unsigned int nAddress)
{
	if (nAddress < DbgMemoryAreaInfo[nDbgCurrentMemoryArea].nLen) {
		return ((unsigned char*)(DbgMemoryAreaInfo[nDbgCurrentMemoryArea].Data))[nAddress ^ nMemdumpAttrib];
	}

	return 0;
}

static void CreateMemdump(int nArea, unsigned int nAddress)
{
	const int nPageSize = PageSize();
	unsigned int (*DbgReadByte)(unsigned int);
	QString szHtml;
	unsigned int pc = nAddress;

	nDbgCurrentMemoryArea = nArea;

	if (nDbgCurrentMemoryArea) {
		DbgReadByte = DbgReadByteArea;
	} else {
		DbgReadByte = SekReadByte;
	}

	for (int i = 0; i < nPageSize; i++, pc += 16) {
		if (i) {
			szHtml += QLatin1Char('\n');
		}
		szHtml += Span("#000000", QString::asprintf("%06x ", pc));
		for (int j = 0; j < 16; j += 2) {
			szHtml += SpanBg("#606060", "#ffffff", QString::asprintf("%02x", DbgReadByte(pc + j)));
			szHtml += SpanBg("#000000", "#a0a0a0", QString::asprintf("%02x", DbgReadByte(pc + j + 1)));
			if (bLargeWindow) {
				szHtml += QLatin1Char(' ');
			}
		}
		szHtml += QLatin1Char(' ');
		QString szText;
		for (int j = 0; j < 16; j++) {
			unsigned char c = DbgReadByte(pc + j);

			if (c == 0x00 || (c >= 0x09 && c <= 0x0D)) {
				szText += Span("#e0e0e0", QStringLiteral("-"));
			} else if (c < 0x20 || (c >= 0x7F && c < 0xA0)) {
				szText += Span("#000000", QStringLiteral("."));
			} else {
				szText += Span("#000000", QString(QChar(c)).toHtmlEscaped());
			}
		}
		szHtml += szText;
	}

	SetPre(pMemdumpWindow, szHtml);
}

static INT32 __cdecl GetMemoryAcb(struct BurnArea* pba)
{
	if (nDbgMemoryAreaCount >= 256) {
		return 0;
	}

	memcpy(DbgMemoryAreaInfo + nDbgMemoryAreaCount, pba, sizeof(BurnArea));

	const QString szAreaName = QString::asprintf("%s - %x bytes", pba->szName, pba->nLen);
	pDisassAreaBox->addItem(szAreaName);
	pMemdumpAreaBox->addItem(szAreaName);

	nDbgMemoryAreaCount++;

	return 0;
}

static int GetMemoryAreas()
{
	nDbgMemoryAreaCount = 1;
	DbgMemoryAreaInfo = (BurnArea*)malloc(256 * sizeof(BurnArea));
	if (DbgMemoryAreaInfo == NULL) {
		return 1;
	}

	pDisassAreaBox->addItem(QStringLiteral("Main CPU memory map"));
	pMemdumpAreaBox->addItem(QStringLiteral("Main CPU memory map"));

	BurnAcb = GetMemoryAcb;
	BurnAreaScan(ACB_MEMORY_ROM | ACB_NVRAM | ACB_MEMCARD | ACB_MEMORY_RAM | ACB_READ, NULL);

	return 0;
}

static void FillAttribBox(QComboBox* pBox, int nArea)
{
	const QSignalBlocker Block(pBox);
	pBox->clear();
	if (nArea) {
		pBox->addItem(QStringLiteral("little-endian 8-bit / big-endian"));
		pBox->addItem(QStringLiteral("little-endian 16-bit"));
		pBox->addItem(QStringLiteral("little-endian 32-bit"));
	} else {
		pBox->addItem(QStringLiteral("Auto"));
	}
	pBox->setCurrentIndex(0);
}

static int SetupDisass(int nArea)
{
	nDisassAddress[0] = 0;
	nDisassArea = nArea;
	nDisassAttrib = 0;

	nDisassCPUType = SekDbgGetCPUType();

	if (nDisassArea) {
		SekDbgFetchByteDisassembler = DbgFetchByteArea;
		SekDbgFetchWordDisassembler = DbgFetchWordArea;
		SekDbgFetchLongDisassembler = DbgFetchLongArea;
	} else {
		SekDbgFetchByteDisassembler = DbgFetchByte;
		SekDbgFetchWordDisassembler = DbgFetchWord;
		SekDbgFetchLongDisassembler = DbgFetchLong;

		nDisassAddress[0] = TraceBack(SekDbgGetRegister(SEK_REG_PC), 5, nDisassCPUType);
	}

	CreateDisass(nDisassAddress[0], nDisassCPUType);
	{
		const QSignalBlocker Block(pDisassAreaBox);
		pDisassAreaBox->setCurrentIndex(nDisassArea);
	}
	FillAttribBox(pDisassAttribBox, nArea);

	return 0;
}

static int SetupMemdump(int nArea)
{
	nMemdumpArea = nArea;
	nMemdumpAddress = 0x000000;
	nMemdumpAttrib = 0;

	CreateMemdump(nMemdumpArea, nMemdumpAddress);
	{
		const QSignalBlocker Block(pMemdumpAreaBox);
		pMemdumpAreaBox->setCurrentIndex(nMemdumpArea);
	}
	FillAttribBox(pMemdumpAttribBox, nArea);

	return 0;
}

static int UpdateCPUState(DbgM68000State* Curr_M68000)
{
	Curr_M68000->a[0] = SekDbgGetRegister(SEK_REG_A0);
	Curr_M68000->a[1] = SekDbgGetRegister(SEK_REG_A1);
	Curr_M68000->a[2] = SekDbgGetRegister(SEK_REG_A2);
	Curr_M68000->a[3] = SekDbgGetRegister(SEK_REG_A3);
	Curr_M68000->a[4] = SekDbgGetRegister(SEK_REG_A4);
	Curr_M68000->a[5] = SekDbgGetRegister(SEK_REG_A5);
	Curr_M68000->a[6] = SekDbgGetRegister(SEK_REG_A6);
	Curr_M68000->a[7] = SekDbgGetRegister(SEK_REG_A7);

	Curr_M68000->d[0] = SekDbgGetRegister(SEK_REG_D0);
	Curr_M68000->d[1] = SekDbgGetRegister(SEK_REG_D1);
	Curr_M68000->d[2] = SekDbgGetRegister(SEK_REG_D2);
	Curr_M68000->d[3] = SekDbgGetRegister(SEK_REG_D3);
	Curr_M68000->d[4] = SekDbgGetRegister(SEK_REG_D4);
	Curr_M68000->d[5] = SekDbgGetRegister(SEK_REG_D5);
	Curr_M68000->d[6] = SekDbgGetRegister(SEK_REG_D6);
	Curr_M68000->d[7] = SekDbgGetRegister(SEK_REG_D7);

	Curr_M68000->pc = SekDbgGetRegister(SEK_REG_PC);
	Curr_M68000->sr = SekDbgGetRegister(SEK_REG_SR);

	Curr_M68000->sp = SekDbgGetRegister(SEK_REG_SP);
	Curr_M68000->usp = SekDbgGetRegister(SEK_REG_USP);
	Curr_M68000->isp = SekDbgGetRegister(SEK_REG_ISP);

	Curr_M68000->irq = SekDbgGetPendingIRQ();

	return 0;
}

static QString Flag(int nDiff, int nCurr, int nMask, const char* pszSet)
{
	return Span((nDiff & nMask) ? "#ff0000" : "#000000", (nCurr & nMask) ? QString::fromLatin1(pszSet) : QString(QChar(0x2022)));
}

static QString Reg32(int nCol, unsigned int nValue)
{
	static const char* CpuColour[] = { "#000000", "#808080", "#ff0000", "#ff6060" };
	return Span(CpuColour[nCol + 1], QString::asprintf("%02x", nValue >> 24)) + Span(CpuColour[nCol], QString::asprintf("%06x", nValue & 0x00FFFFFF));
}

static void CreateCPUInfo(bool bUpdate, DbgM68000State* Curr_M68000, DbgM68000State* Prev_M68000)
{
	const QString szDot = Span("#808080", QString(QChar(0x00B7)));
	QString szHtml;
	int col;

	if (bUpdate) {
		UpdateCPUState(Curr_M68000);
	}

	const int curr_sr = Curr_M68000->sr;
	const int diff_sr = Prev_M68000->sr ^ curr_sr;

	szHtml += QStringLiteral("SR  ");
	if (nDisassCPUType >= M68K_CPU_TYPE_68EC020) {
		if (diff_sr & 0xC000) {
			szHtml += Span("#ff0000", QString::asprintf("T%i", curr_sr >> 14));
		} else {
			szHtml += QString(2, QChar(0x2022));
		}
	} else {
		szHtml += Flag(diff_sr, curr_sr, 0x8000, "T") + szDot;
	}
	szHtml += Flag(diff_sr, curr_sr, 0x2000, "S");
	if (nDisassCPUType >= M68K_CPU_TYPE_68EC020) {
		szHtml += Flag(diff_sr, curr_sr, 0x1000, "M");
	} else {
		szHtml += szDot;
	}
	szHtml += szDot;
	szHtml += Span((diff_sr & 0x0700) ? "#ff0000" : "#000000", QString::asprintf("IM%i", (curr_sr & 0x0700) >> 8));
	szHtml += szDot + szDot + szDot;
	szHtml += Flag(diff_sr, curr_sr, 0x10, "X") + Flag(diff_sr, curr_sr, 0x08, "N") + Flag(diff_sr, curr_sr, 0x04, "Z") + Flag(diff_sr, curr_sr, 0x02, "V") + Flag(diff_sr, curr_sr, 0x01, "C");
	szHtml += QStringLiteral(" ");
	szHtml += Span((diff_sr & 0xFF00) ? "#ff0000" : "#000000", QString::asprintf("%02x", curr_sr >> 8));
	szHtml += Span((diff_sr & 0x00FF) ? "#ff0000" : "#000000", QString::asprintf("%02x", curr_sr & 0xFF));
	szHtml += QLatin1Char('\n');

	if (Curr_M68000->irq & 7) {
		szHtml += QString::asprintf("IRQ %i ", Curr_M68000->irq & 7) + Span("#808080", QStringLiteral("pending"));
	} else {
		szHtml += Span("#808080", QStringLiteral("IRQ 0 pending"));
	}
	col = (Curr_M68000->pc ^ Prev_M68000->pc) ? 2 : 0;
	szHtml += QStringLiteral("  PC  ") + Reg32(col, Curr_M68000->pc) + QStringLiteral("\n\n");

	for (int i = 0; i < 8; i++) {
		col = (Curr_M68000->d[i] ^ Prev_M68000->d[i]) ? 2 : 0;
		szHtml += QString::asprintf("D%i  ", i) + Span(col ? "#ff0000" : "#000000", QString::asprintf("%08x", Curr_M68000->d[i]));

		col = (Curr_M68000->a[i] ^ Prev_M68000->a[i]) ? 2 : 0;
		szHtml += QString::asprintf("  A%i  ", i) + Reg32(col, Curr_M68000->a[i]) + QLatin1Char('\n');
	}
	szHtml += QLatin1Char('\n');

	if (nDisassCPUType >= M68K_CPU_TYPE_68EC020) {
		col = (Curr_M68000->vbr ^ Prev_M68000->vbr) ? 2 : 0;
		szHtml += QStringLiteral("VBR ") + Reg32(col, Curr_M68000->vbr);
		col = (Curr_M68000->msp ^ Prev_M68000->msp) ? 2 : 0;
		szHtml += QStringLiteral("  MSP ") + Reg32(col, Curr_M68000->msp) + QLatin1Char('\n');
	}

	col = (Curr_M68000->isp ^ Prev_M68000->isp) ? 2 : 0;
	szHtml += QStringLiteral("ISP ") + Reg32(col, Curr_M68000->isp);
	col = (Curr_M68000->usp ^ Prev_M68000->usp) ? 2 : 0;
	szHtml += QStringLiteral("  USP ") + Reg32(col, Curr_M68000->usp) + QLatin1Char('\n');

	szHtml += QString::asprintf("\ncycle%7i ", SekTotalCycles());
	if (nSekCyclesScanline) {
		szHtml += QString::asprintf("scanline %3i", SekCurrentScanline());
	} else {
		szHtml += Span("#808080", QStringLiteral("scanline ---"));
	}

	SetPre(pCpuInfoWindow, szHtml);

	if (bUpdate) {
		memcpy(Prev_M68000, Curr_M68000, sizeof(DbgM68000State));
	}
}

static void SetHaltedButtons(bool bHalted)
{
	pGoButton->setText(bHalted ? QStringLiteral("Go!") : QStringLiteral("Halt"));
	pStepFrameButton->setEnabled(bHalted);
	pStepIntoButton->setEnabled(bHalted);
	pStepButton->setEnabled(bHalted);
	pSkipButton->setEnabled(bHalted);
}

static void BreakpointProcessing(const QString& szMessage)
{
	if (pDbgDlg == NULL) {
		return;
	}

	bBreakpointHit = true;
	AudBlankSound();

	SekDbgEnableBreakpoints();

	AddFeedback("#0000ff", szMessage);

	CreateCPUInfo(true, &curr_m68000, &prev_m68000);
	CreateDisass(TraceBack(SekDbgGetRegister(SEK_REG_PC), 5, nDisassCPUType), nDisassCPUType);

	SetHaltedButtons(true);

	QEventLoop Loop;
	pBreakpointLoop = &Loop;
	Loop.exec();
	pBreakpointLoop = NULL;
	bBreakpointHit = false;
}

static void BreakpointHitRead(UINT32 address, INT32 breakpoint)
{
	BreakpointProcessing(QString::asprintf("Breakpoint R%i! read <- %06x", breakpoint, address));
}

static void BreakpointHitFetch(UINT32 address, INT32 breakpoint)
{
	if (breakpoint == 0) {
		SekDbgSetBreakpointFetch(0, 0);
		BreakpointProcessing(QString::asprintf("Step complete! PC == %06x", address));
	} else {
		BreakpointProcessing(QString::asprintf("Breakpoint P%i! PC == %06x", breakpoint, address));
	}
}

static void BreakpointHitWrite(UINT32 address, INT32 breakpoint)
{
	BreakpointProcessing(QString::asprintf("Breakpoint W%i! write -> %06x", breakpoint, address));
}

static void BreakpointContinue()
{
	if (bBreakpointHit && pBreakpointLoop) {
		pBreakpointLoop->quit();
	}
}

static int cmd_exit(char* /*arg*/)
{
	pDbgDlg->reject();

	return 0;
}

static int cmd_disass(char* arg)
{
	char* pos = arg;
	long address;

	if (*pos == '>') {
		unsigned int start, end;
		char filename[MAX_PATH] = "";
		char* fn;

		pos++;

		SKIP_WS(pos);

		fn = pos;

		if (*pos == '\"') {
			fn++;
			pos++;
			FIND_QT(pos);
			strncpy(filename, fn, ((size_t)(pos - fn) < sizeof(filename) - 1) ? (size_t)(pos - fn) : sizeof(filename) - 1);
			if (*pos) {
				pos++;
			}
		} else {
			FIND_WS(pos);
			strncpy(filename, fn, ((size_t)(pos - fn) < sizeof(filename) - 1) ? (size_t)(pos - fn) : sizeof(filename) - 1);
		}

		start = strtol(pos, &pos, 16);
		end = strtol(pos, &pos, 16);

		CreateDisassFile(filename, start, end, nDisassCPUType);

		return 0;
	}

	if (*pos == '\0') {
		pActiveWindow = pDisassWindow;

		return 0;
	}

	if (!strcasecmp(pos, "pc")) {
		CreateDisass(TraceBack(SekDbgGetRegister(SEK_REG_PC), 5, nDisassCPUType), nDisassCPUType);

		pActiveWindow = pDisassWindow;

		return 0;
	}

	address = strtol(pos, &pos, 16);
	if (address > 0x00FFFFFE || address < 0) {
		return 1;
	}

	CreateDisass(address & 0xFFFFFE, nDisassCPUType);

	pActiveWindow = pDisassWindow;

	return 0;
}

static int cmd_memdump(char* arg)
{
	char* pos = arg;
	long address = 0;

	if (*pos == '\0') {
		pActiveWindow = pMemdumpWindow;

		return 0;
	}

	if (!strcasecmp(pos, "pc")) {
		address = SekDbgGetRegister(SEK_REG_PC) - 5 * 16;
	}
	if (!strcasecmp(pos, "sp")) {
		address = SekDbgGetRegister(SEK_REG_SP);
	}

	if (!address) {
		address = strtol(pos, &pos, 16);
	}

	if (address > 0x00FFFFFE || address < 0) {
		return 1;
	}

	nMemdumpAddress = address;
	CreateMemdump(nMemdumpArea, nMemdumpAddress);

	pActiveWindow = pMemdumpWindow;

	return 0;
}

static int cmd_go(char* arg)
{
	char* pos = arg;
	long address = strtol(pos, &pos, 16);

	curr_m68000 = prev_m68000;
	if (address) {
		SekDbgSetRegister(SEK_REG_PC, address);
	}

	SetHaltedButtons(false);

	AddFeedback("#000000", QString::asprintf("Running, start at PC = %06x", SekDbgGetRegister(SEK_REG_PC)));

	if (bRunPause) {
		SetPauseMode(false);
	}
	BreakpointContinue();

	return 0;
}

static int cmd_halt(char* /*arg*/)
{
	SekDbgSetBreakpointFetch(0, 0);

	SetHaltedButtons(true);

	if (!bRunPause) {
		SetPauseMode(true);

		CreateDisass(TraceBack(SekGetPC(-1), 5, nDisassCPUType), nDisassCPUType);
		CreateCPUInfo(true, &curr_m68000, &prev_m68000);
	}

	AddFeedback("#000000", QString::asprintf("Stopped, PC = %06x", SekDbgGetRegister(SEK_REG_PC)));

	return 0;
}

static int cmd_setbp(char* arg)
{
	char* pos = arg;
	QString szText;
	long number, address;

	SKIP_WS(pos);

	switch (*pos) {
		case 'r': {
			number = strtol(pos + 1, &pos, 16);
			address = strtol(pos, &pos, 16);

			if (number < 1 || number > 8) {
				return 1;
			}

			szText = address ? QString::asprintf("Breakpoint R%li: read <- %06lx", number, address) : QString::asprintf("Breakpoint R%li: disabled", number);

			SekDbgSetBreakpointDataRead(address, number);

			break;
		}
		case 'w': {
			number = strtol(pos + 1, &pos, 16);
			address = strtol(pos, &pos, 16);

			if (number < 1 || number > 8) {
				return 1;
			}

			szText = address ? QString::asprintf("Breakpoint W%li: write -> %06lx", number, address) : QString::asprintf("Breakpoint W%li: disabled", number);

			SekDbgSetBreakpointDataWrite(address, number);

			break;
		}
		case 'p': {
			number = strtol(pos + 1, &pos, 16);
			address = strtol(pos, &pos, 16);

			if (number < 1 || number > 8) {
				return 1;
			}

			szText = address ? QString::asprintf("Breakpoint P%li: PC == %06lx", number, address) : QString::asprintf("Breakpoint P%li: disabled", number);

			SekDbgSetBreakpointFetch(address, number);

			break;
		}
	}

	AddFeedback("#000000", szText);

	return 0;
}

static int cmd_frame(char* /*arg*/)
{
	SetPauseMode(true);

	prev_m68000 = curr_m68000;

	if (bBreakpointHit) {
		BreakpointContinue();
		return 0;
	}

	SekClose();
	VidFrame();
	VidPaint(0);
	SekOpen(0);

	CreateDisass(TraceBack(SekGetPC(-1), 5, nDisassCPUType), nDisassCPUType);
	CreateCPUInfo(true, &curr_m68000, &prev_m68000);

	AddFeedback("#000000", QString::asprintf("Stepped frame, PC = %06x", SekDbgGetRegister(SEK_REG_PC)));

	return 0;
}

static int cmd_single(char* /*arg*/)
{
	char buf[100] = "";
	char szZero[] = "0";

	int size = m68k_disassemble(buf, SekDbgGetRegister(SEK_REG_PC), nDisassCPUType);

	SekDbgSetBreakpointFetch(SekDbgGetRegister(SEK_REG_PC) + size, 0);

	return cmd_go(szZero);
}

static int cmd_into(char* /*arg*/)
{
	char szZero[] = "0";

	SekDbgEnableSingleStep();

	return cmd_go(szZero);
}

static int cmd_skip(char* /*arg*/)
{
	char buf[100] = "";

	int size = m68k_disassemble(buf, SekDbgGetRegister(SEK_REG_PC), nDisassCPUType);

	prev_m68000 = curr_m68000;

	SekDbgSetRegister(SEK_REG_PC, SekDbgGetRegister(SEK_REG_PC) + size);

	CreateCPUInfo(true, &curr_m68000, &prev_m68000);
	CreateDisass(TraceBack(SekDbgGetRegister(SEK_REG_PC), 5, nDisassCPUType), nDisassCPUType);

	return 0;
}

static struct { const char* cmdstring; int (*cmdfunction)(char*); } CommandList[] = {
	{ "",			NULL },

	{ "x",			cmd_exit	}, { "exit",		cmd_exit	},
	{ "d",			cmd_disass	}, { "dasm",		cmd_disass	},
	{ "m",			cmd_memdump	}, { "mem",			cmd_memdump	},

	{ "g",			cmd_go		}, { "go",			cmd_go		}, { "go!",		cmd_go		},
	{ "h",			cmd_halt	}, { "halt",		cmd_halt	},

	{ "ss",			cmd_single	}, { "step",		cmd_single	},
	{ "si",			cmd_into	}, { "step into",	cmd_into	},
	{ "sk",			cmd_skip	}, { "skip",		cmd_skip	},

	{ "sf",			cmd_frame	}, { "step frame",	cmd_frame	},

	{ "sb",			cmd_setbp	},

	{ NULL,		NULL }
};

static int ExecuteCommand(const char* pszCommand)
{
	char cmd[64] = "";
	char cmdonly[8] = "";

	strncpy(cmd, pszCommand, sizeof(cmd) - 1);
	char* pos = cmd;

	SKIP_WS(pos);

	for (int i = 0; *pos && !isspace((unsigned char)*pos) && i < (int)sizeof(cmdonly) - 1; i++) {
		cmdonly[i] = *pos++;
	}

	SKIP_WS(pos);

	DbgSekOpen Open;

	for (int i = 0; CommandList[i].cmdstring; i++) {
		if (!strcasecmp(cmdonly, CommandList[i].cmdstring)) {
			if (CommandList[i].cmdfunction) {
				return CommandList[i].cmdfunction(pos);
			}

			return 0;
		}
	}

	return 1;
}

static void ScrollWindow(QWidget* pWindow, int nScrollLines)
{
	const int nPageSize = PageSize();
	DbgSekOpen Open;

	if (pWindow == pDisassWindow) {
		if (nScrollLines < 0) {
			if (nScrollLines & 1) {
				CreateDisass(nDisassAddress[0] < 2 ? 0 : nDisassAddress[0] - 2, nDisassCPUType);
			} else {
				CreateDisass(TraceBack(nDisassAddress[0], -nScrollLines / 2, nDisassCPUType), nDisassCPUType);
			}
		}
		if (nScrollLines > 0) {
			if (nScrollLines & 1) {
				CreateDisass(nDisassAddress[0] >= 0x00FFFFFE ? 0x00FFFFFE : nDisassAddress[0] + 2, nDisassCPUType);
			} else {
				if (nDisassAddress[0] >= 0x00FFFFFE) {
					nDisassAddress[1] = 0x00FFFFFE;
				}
				CreateDisass(nDisassAddress[(nScrollLines / 2 < nPageSize) ? nScrollLines / 2 : nPageSize - 1], nDisassCPUType);
			}
		}
	}

	if (pWindow == pMemdumpWindow) {
		const int nAreaSize = nMemdumpArea ? DbgMemoryAreaInfo[nMemdumpArea].nLen : 0x01000000;

		if (nScrollLines & 1) {
			nMemdumpAddress += (nScrollLines < 0) ? -1 : 1;
		} else {
			nMemdumpAddress += 8 * nScrollLines;
		}
		if (nMemdumpAddress > nAreaSize - nPageSize * 16) {
			nMemdumpAddress = nAreaSize - nPageSize * 16;
		}
		if (nMemdumpAddress < 0) {
			nMemdumpAddress = 0;
		}
		CreateMemdump(nMemdumpArea, nMemdumpAddress);
	}
}

class DebuggerEventFilter : public QObject
{
public:
	using QObject::QObject;

protected:
	bool eventFilter(QObject* pObject, QEvent* pEvent) override
	{
		QWidget* pWindow = (pObject == pCommandLine) ? pActiveWindow : qobject_cast<QWidget*>(pObject);
		if (pObject != pCommandLine && pWindow) {
			while (pWindow && pWindow != pDisassWindow && pWindow != pMemdumpWindow) {
				pWindow = pWindow->parentWidget();
			}
		}
		if (pWindow == NULL) {
			return false;
		}

		const int nPageSize = PageSize();
		int nScrollLines = 0;

		if (pEvent->type() == QEvent::Wheel) {
			static int nWheelDelta = 0;
			nWheelDelta -= static_cast<QWheelEvent*>(pEvent)->angleDelta().y();
			if (abs(nWheelDelta) >= 120) {
				nScrollLines = 2 * (nWheelDelta / 120);
				nWheelDelta %= 120;
			}
			if (nScrollLines) {
				ScrollWindow(pWindow, nScrollLines);
			}
			return true;
		}

		if (pEvent->type() == QEvent::KeyPress && (bBreakpointHit || bRunPause)) {
			QKeyEvent* pKey = static_cast<QKeyEvent*>(pEvent);
			const bool bCtrl = pKey->modifiers() & Qt::ControlModifier;
			const int nPage = 2 * (nPageSize - ((pWindow == pDisassWindow) ? 1 : 0));
			switch (pKey->key()) {
				case Qt::Key_Up:		nScrollLines = bCtrl ? -1 : -2; break;
				case Qt::Key_Down:		nScrollLines = bCtrl ? 1 : 2; break;
				case Qt::Key_PageUp:	nScrollLines = -nPage; break;
				case Qt::Key_PageDown:	nScrollLines = nPage; break;
				default: break;
			}
			if (nScrollLines) {
				ScrollWindow(pWindow, nScrollLines);
				return true;
			}
		}

		return false;
	}
};

static QTextEdit* NewView(const QFont& Font, int nColumns, int nRows)
{
	QTextEdit* pView = new QTextEdit();
	pView->setReadOnly(true);
	pView->setLineWrapMode(QTextEdit::NoWrap);
	pView->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	pView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	pView->setFont(Font);
	pView->document()->setDefaultFont(Font);
	QPalette Palette = pView->palette();
	Palette.setColor(QPalette::Base, Qt::white);
	Palette.setColor(QPalette::Text, Qt::black);
	pView->setPalette(Palette);
	const QFontMetrics Metrics(Font);
	pView->setFixedSize(Metrics.horizontalAdvance(QLatin1Char('M')) * nColumns + 12, Metrics.lineSpacing() * nRows + 12);
	return pView;
}

static QPushButton* NewButton(const QString& szText, void (*Handler)())
{
	QPushButton* pButton = new QPushButton(szText);
	pButton->setAutoDefault(false);
	QObject::connect(pButton, &QPushButton::clicked, pDbgDlg, [Handler] { Handler(); });
	return pButton;
}

static void CreateDialog()
{
	QFont Font(QStringLiteral("monospace"), bLargeWindow ? 11 : 8);
	Font.setStyleHint(QFont::TypeWriter);
	Font.setFixedPitch(true);
	const int nPageSize = PageSize();

	pDbgDlg = new QDialog();
	pDbgDlg->setWindowTitle(QStringLiteral("FB Neo debugger"));

	pDisassWindow = NewView(Font, bLargeWindow ? 70 : 46, nPageSize);
	pMemdumpWindow = NewView(Font, bLargeWindow ? 70 : 63, nPageSize);
	pCpuInfoWindow = NewView(Font, 32, 16);
	pFeedbackWindow = NewView(Font, 32, 16);
	pDisassWindow->setFixedHeight(pCpuInfoWindow->height());
	pMemdumpWindow->setFixedHeight(pFeedbackWindow->height());

	pDisassAreaBox = new QComboBox();
	pDisassAttribBox = new QComboBox();
	pMemdumpAreaBox = new QComboBox();
	pMemdumpAttribBox = new QComboBox();

	pCommandLine = new QLineEdit();
	pCommandLine->setMaxLength(63);
	pCommandLine->setFont(Font);
	QPushButton* pExecute = new QPushButton(QStringLiteral("Execute"));
	pExecute->setDefault(true);

	QGridLayout* pGrid = new QGridLayout(pDbgDlg);

	QHBoxLayout* pDisassBar = new QHBoxLayout();
	pDisassBar->addWidget(new QLabel(QStringLiteral("Disassembly")));
	pDisassBar->addWidget(pDisassAreaBox, 1);
	pDisassBar->addWidget(new QLabel(QStringLiteral("Endianness")));
	pDisassBar->addWidget(pDisassAttribBox);
	pGrid->addLayout(pDisassBar, 0, 0);
	pGrid->addWidget(new QLabel(QStringLiteral("Internal CPU state")), 0, 1);
	pGrid->addWidget(pDisassWindow, 1, 0);
	pGrid->addWidget(pCpuInfoWindow, 1, 1);

	QHBoxLayout* pMemdumpBar = new QHBoxLayout();
	pMemdumpBar->addWidget(new QLabel(QStringLiteral("Memory map")));
	pMemdumpBar->addWidget(pMemdumpAreaBox, 1);
	pMemdumpBar->addWidget(new QLabel(QStringLiteral("Endianness")));
	pMemdumpBar->addWidget(pMemdumpAttribBox);
	pGrid->addLayout(pMemdumpBar, 2, 0);
	pGrid->addWidget(new QLabel(QStringLiteral("Debugger messages")), 2, 1);
	pGrid->addWidget(pMemdumpWindow, 3, 0);
	pGrid->addWidget(pFeedbackWindow, 3, 1);

	QHBoxLayout* pCommandBar = new QHBoxLayout();
	pCommandBar->addWidget(pCommandLine, 1);
	pCommandBar->addWidget(pExecute);
	pGrid->addLayout(pCommandBar, 4, 0, 1, 2);

	pGoButton = NewButton(QStringLiteral("Go!"), [] {
		ExecuteCommand((bRunPause || bBreakpointHit) ? "g" : "h");
	});
	pStepFrameButton = NewButton(QStringLiteral("Step frame"), [] { ExecuteCommand("sf"); });
	pStepButton = NewButton(QStringLiteral("Step"), [] { ExecuteCommand("ss"); });
	pStepIntoButton = NewButton(QStringLiteral("Step into"), [] { ExecuteCommand("si"); });
	pSkipButton = NewButton(QStringLiteral("Skip"), [] { ExecuteCommand("sk"); });
	QPushButton* pShot = NewButton(QStringLiteral("Screenshot"), [] { MakeScreenShot(0); });
	QPushButton* pExit = NewButton(QStringLiteral("Exit"), [] { pDbgDlg->reject(); });

	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addWidget(pShot);
	pButtons->addStretch(1);
	pButtons->addWidget(pSkipButton);
	pButtons->addWidget(pStepIntoButton);
	pButtons->addWidget(pStepButton);
	pButtons->addWidget(pStepFrameButton);
	pButtons->addWidget(pGoButton);
	pButtons->addWidget(pExit);
	pGrid->addLayout(pButtons, 5, 0, 1, 2);

	DebuggerEventFilter* pFilter = new DebuggerEventFilter(pDbgDlg);
	pDisassWindow->viewport()->installEventFilter(pFilter);
	pMemdumpWindow->viewport()->installEventFilter(pFilter);
	pDisassWindow->installEventFilter(pFilter);
	pMemdumpWindow->installEventFilter(pFilter);
	pCommandLine->installEventFilter(pFilter);

	QObject::connect(pExecute, &QPushButton::clicked, pDbgDlg, [] {
		const QByteArray szCommand = pCommandLine->text().toLower().toLatin1();
		pCommandLine->clear();
		ExecuteCommand(szCommand.constData());
		pCommandLine->setFocus();
	});
	QObject::connect(pCommandLine, &QLineEdit::returnPressed, pExecute, &QPushButton::click);

	QObject::connect(pDisassAreaBox, QOverload<int>::of(&QComboBox::activated), pDbgDlg, [](int nIndex) {
		DbgSekOpen Open;
		SetupDisass(nIndex);
	});
	QObject::connect(pDisassAttribBox, QOverload<int>::of(&QComboBox::activated), pDbgDlg, [](int nIndex) {
		DbgSekOpen Open;
		nDisassAttrib = nIndex;
		CreateDisass(nDisassAddress[0], nDisassCPUType);
	});
	QObject::connect(pMemdumpAreaBox, QOverload<int>::of(&QComboBox::activated), pDbgDlg, [](int nIndex) {
		DbgSekOpen Open;
		SetupMemdump(nIndex);
	});
	QObject::connect(pMemdumpAttribBox, QOverload<int>::of(&QComboBox::activated), pDbgDlg, [](int nIndex) {
		DbgSekOpen Open;
		nMemdumpAttrib = nIndex;
		CreateMemdump(nMemdumpArea, nMemdumpAddress);
	});
	QObject::connect(pDbgDlg, &QDialog::finished, pDbgDlg, [] { DebugExit(); });
}

#endif

int DebugExit()
{
#if defined (FBNEO_DEBUG)
	if (pDbgDlg == NULL) {
		return 0;
	}

	if (DbgMemoryAreaInfo) {
		free(DbgMemoryAreaInfo);
		DbgMemoryAreaInfo = NULL;
	}

	QDialog* pDlg = pDbgDlg;
	pDbgDlg = NULL;
	pDisassWindow = pMemdumpWindow = pCpuInfoWindow = pFeedbackWindow = NULL;
	pActiveWindow = NULL;
	pDlg->hide();
	pDlg->deleteLater();

	SekDbgDisableBreakpoints();
	SekDbgBreakpointHandlerRead = NULL;
	SekDbgBreakpointHandlerFetch = NULL;
	SekDbgBreakpointHandlerWrite = NULL;

	if (bBreakpointHit) {
		if (pBreakpointLoop) {
			pBreakpointLoop->quit();
		}
		bBreakpointHit = false;
		POST_INITIALISE_MESSAGE;
	}

	SetPauseMode(bOldPause);
#endif

	return 0;
}

bool DbgIsOpen()
{
#if defined (FBNEO_DEBUG)
	return pDbgDlg != NULL;
#else
	return false;
#endif
}

int DebugCreate()
{
#if defined (FBNEO_DEBUG)
	if (DebugCPU_SekInitted == 0) {
		return 1;
	}

	if (bDrvOkay == 0) {
		return 1;
	}

	if (pDbgDlg) {
		pDbgDlg->raise();
		pDbgDlg->activateWindow();
		return 0;
	}

	AudBlankSound();

	QScreen* pScreen = QGuiApplication::primaryScreen();
	const QRect WorkArea = pScreen ? pScreen->availableGeometry() : QRect(0, 0, 1024, 768);
	bLargeWindow = (WorkArea.width() >= 1024 && WorkArea.height() >= 768);

	CreateDialog();

	pActiveWindow = pDisassWindow;
	bBreakpointHit = false;

	InitFeedback();
	GetMemoryAreas();

	{
		DbgSekOpen Open;
		SetupDisass(0);
		SetupMemdump(0);
		UpdateCPUState(&prev_m68000);
		CreateCPUInfo(true, &curr_m68000, &prev_m68000);
	}

	SekDbgBreakpointHandlerRead = BreakpointHitRead;
	SekDbgBreakpointHandlerFetch = BreakpointHitFetch;
	SekDbgBreakpointHandlerWrite = BreakpointHitWrite;

	bOldPause = bRunPause;
	SetPauseMode(true);

	pDbgDlg->winId();
	if (pDbgDlg->windowHandle() && ScrnGetTopWindow()) {
		pDbgDlg->windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	pDbgDlg->show();
	pCommandLine->setFocus();

	return 0;
#else
	return 1;
#endif
}
