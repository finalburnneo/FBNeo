#include <QProgressDialog>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QImage>
#include <QPixmap>
#include <QFileInfo>
#include <vector>

#include "burner.h"

bool bEnableIcons      = 0;
bool bIconsOnlyParents = 1;
bool bIconsByHardwares = 0;
int  nIconsSize        = ICON_16x16;
int  nIconsSizeXY      = 16;

enum {
	ICON_MEGADRIVE,
	ICON_PCE,
	ICON_SGX,
	ICON_TG16,
	ICON_SG1000,
	ICON_COLECO,
	ICON_SMS,
	ICON_GG,
	ICON_MSX,
	ICON_SPECTRUM,
	ICON_NES,
	ICON_FDS,
	ICON_SNES,
	ICON_GBA,
	ICON_NGPC,
	ICON_NGP,
	ICON_CHANNELF,
	ICON_ASTROHOME,
	ICON_ATARI2600,
	ICON_ENUMEND
};

static std::vector<QPixmap> IconsCache;
static bool bIconsLoaded = false;

void DestroyDrvIconsCache()
{
	IconsCache.clear();
	IconsCache.shrink_to_fit();
	bIconsLoaded = false;
	nIconsSizeXY = 16;
}

static QPixmap IconFromData(const QByteArray& Data)
{
	QImage Image;
	if (!Image.loadFromData(Data, "ICO")) {
		return QPixmap();
	}
	if (Image.width() != nIconsSizeXY || Image.height() != nIconsSizeXY) {
		Image = Image.scaled(nIconsSizeXY, nIconsSizeXY, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
	}
	return QPixmap::fromImage(Image);
}

void CreateDrvIconsCache()
{
	if (!bEnableIcons) {
		nIconsSizeXY = 16;
		return;
	}

	DestroyDrvIconsCache();

	switch (nIconsSize) {
		case ICON_16x16: nIconsSizeXY = 16; break;
		case ICON_24x24: nIconsSizeXY = 24; break;
		case ICON_32x32: nIconsSizeXY = 32; break;
	}

	const UINT32 nDrvCount = nBurnDrvCount;
	const UINT32 nAllCount = nDrvCount + ICON_ENUMEND + 1;
	IconsCache.assign(nAllCount, QPixmap());

	char szZipName[MAX_PATH * 2];
	snprintf(szZipName, sizeof(szZipName), "%s%s", szAppIconsPath, "icons");
	const bool bUsingZip = QFileInfo::exists(QString::fromUtf8(szZipName) + QStringLiteral(".zip")) || QFileInfo::exists(QString::fromUtf8(szZipName) + QStringLiteral(".7z"));

	static const char* szConsIcon[ICON_ENUMEND + 1] = {
		"icon_md", "icon_pce", "icon_sgx", "icon_tg", "icon_sg1k", "icon_cv", "icon_sms", "icon_gg", "icon_msx", "icon_spec",
		"icon_nes", "icon_fds", "icon_snes", "icon_gba", "icon_ngpc", "icon_ngp", "icon_chf", "icon_astro", "icon_a2600", "icon_arc"
	};
	static const char* szConsIconAlt[ICON_ENUMEND + 1] = {
		NULL, NULL, NULL, "icon_tg16", NULL, NULL, NULL, NULL, NULL, "icon_zx",
		NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL
	};

	QProgressDialog Progress(QString::fromUtf8(FBALoadStringEx(hAppInst, IDS_CACHING_ICONS, true)), QStringLiteral("Cancel"), 0, (int)nAllCount);
	Progress.setWindowTitle(QStringLiteral(APP_TITLE));
	Progress.setWindowModality(Qt::ApplicationModal);
	Progress.setMinimumDuration(300);
	QElapsedTimer Timer;
	Timer.start();

	const UINT32 nBackup = nBurnDrvActive;
	for (UINT32 nDrvIndex = 0; nDrvIndex < nAllCount; nDrvIndex++) {
		if (Timer.elapsed() >= 50) {
			Timer.restart();
			Progress.setValue((int)nDrvIndex);
			QCoreApplication::processEvents();
			if (Progress.wasCanceled()) {
				break;
			}
		}

		QString szName;
		if (nDrvIndex < nDrvCount) {
			nBurnDrvActive = nDrvIndex;
			const INT32 nFlag = BurnDrvGetFlags();
			const char* pszParent = BurnDrvGetTextA(DRV_PARENT);
			szName = QString::fromUtf8(BurnDrvGetTextA(DRV_NAME));
			if ((NULL != pszParent) && (nFlag & BDF_CLONE)) {
				continue;
			}
		} else {
			szName = QString::fromUtf8(szConsIcon[nDrvIndex - nDrvCount]);
		}

		auto LoadIconData = [&](const QString& szIcon) {
			QByteArray Data;
			if (bUsingZip) {
				void* pBuf = NULL;
				INT32 nLen = 0;
				const QByteArray szImage = (QStringLiteral("icons/") + szIcon + QStringLiteral(".ico")).toUtf8();
				if (ZipLoadOneFile(szZipName, szImage.constData(), &pBuf, &nLen) == 0 && pBuf) {
					Data = QByteArray((const char*)pBuf, nLen);
					free(pBuf);
				}
			} else {
				FILE* fp = _tfopen((QString::fromUtf8(szAppIconsPath) + szIcon + QStringLiteral(".ico")).toUtf8().constData(), _T("rb"));
				if (fp) {
					fseek(fp, 0, SEEK_END);
					const long nLen = ftell(fp);
					rewind(fp);
					if (nLen > 0) {
						Data.resize(nLen);
						if (fread(Data.data(), 1, nLen, fp) != (size_t)nLen) Data.clear();
					}
					fclose(fp);
				}
			}
			return Data;
		};
		QByteArray Data = LoadIconData(szName);
		if (Data.isEmpty() && nDrvIndex >= nDrvCount && szConsIconAlt[nDrvIndex - nDrvCount]) {
			Data = LoadIconData(QString::fromUtf8(szConsIconAlt[nDrvIndex - nDrvCount]));
		}
		if (!Data.isEmpty()) {
			IconsCache[nDrvIndex] = IconFromData(Data);
		}
	}
	nBurnDrvActive = nBackup;
	Progress.setValue((int)nAllCount);

	bIconsLoaded = true;
}

QPixmap DrvIcon(UINT32 nDrv)
{
	if (!bEnableIcons || !bIconsLoaded || nDrv >= nBurnDrvCount || IconsCache.size() < nBurnDrvCount + ICON_ENUMEND + 1) {
		return QPixmap();
	}

	const UINT32 nDrvCount = nBurnDrvCount;
	const UINT32 nBackup = nBurnDrvActive;
	nBurnDrvActive = nDrv;
	const INT32 nFlag = BurnDrvGetFlags();
	const INT32 nCode = BurnDrvGetHardwareCode();
	const char* pszParent = BurnDrvGetTextA(DRV_PARENT);
	nBurnDrvActive = nBackup;

	if (bIconsOnlyParents && (NULL != pszParent) && (nFlag & BDF_CLONE)) {
		return QPixmap();
	}

	if (bIconsByHardwares) {
		const INT32 nHw = nCode & HARDWARE_PUBLIC_MASK;
		INT32 nIcon = ICON_ENUMEND;
		if (nHw == HARDWARE_SEGA_MEGADRIVE || nHw == HARDWARE_SEGA_MEGACD || nHw == HARDWARE_SEGA_32X) nIcon = ICON_MEGADRIVE;
		else if (nHw == HARDWARE_PCENGINE_PCENGINE)		nIcon = ICON_PCE;
		else if (nHw == HARDWARE_PCENGINE_TG16)			nIcon = ICON_TG16;
		else if (nHw == HARDWARE_PCENGINE_SGX)			nIcon = ICON_SGX;
		else if (nHw == HARDWARE_SEGA_SG1000)			nIcon = ICON_SG1000;
		else if (nHw == HARDWARE_COLECO)				nIcon = ICON_COLECO;
		else if (nHw == HARDWARE_SEGA_MASTER_SYSTEM)	nIcon = ICON_SMS;
		else if (nHw == HARDWARE_SEGA_GAME_GEAR)		nIcon = ICON_GG;
		else if (nHw == HARDWARE_MSX)					nIcon = ICON_MSX;
		else if (nHw == HARDWARE_SPECTRUM)				nIcon = ICON_SPECTRUM;
		else if (nHw == HARDWARE_NES)					nIcon = ICON_NES;
		else if (nHw == HARDWARE_FDS)					nIcon = ICON_FDS;
		else if (nHw == HARDWARE_SNES)					nIcon = ICON_SNES;
		else if (nHw == HARDWARE_GBA)					nIcon = ICON_GBA;
		else if ((nCode & HARDWARE_SNK_NGPC) == HARDWARE_SNK_NGPC) nIcon = ICON_NGPC;
		else if (nHw == HARDWARE_SNK_NGP)				nIcon = ICON_NGP;
		else if (nHw == HARDWARE_CHANNELF)				nIcon = ICON_CHANNELF;
		else if (nHw == HARDWARE_ASTROHOME)				nIcon = ICON_ASTROHOME;
		else if (nHw == HARDWARE_ATARI2600)				nIcon = ICON_ATARI2600;
		return IconsCache[nDrvCount + nIcon];
	}

	if ((NULL != pszParent) && (nFlag & BDF_CLONE)) {
		const INT32 nParentDrv = BurnDrvGetIndex((char*)pszParent);
		return (nParentDrv >= 0) ? IconsCache[nParentDrv] : QPixmap();
	}
	return IconsCache[nDrv];
}
