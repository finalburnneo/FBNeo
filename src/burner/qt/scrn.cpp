#include <QGuiApplication>
#include <QStyleHints>
#include <QBoxLayout>
#include <QGridLayout>
#include <QPushButton>
#include <QLabel>
#include <QComboBox>
#include <QDialog>
#include <QWindow>
#include <QScreen>
#include <QOpenGLContext>
#include <QSurfaceFormat>
#include <QKeyEvent>
#include <QExposeEvent>
#include <QElapsedTimer>
#include <QTimer>
#include <QMainWindow>
#include <QPalette>
#include <QPainter>
#include <QPaintEvent>
#include <QMenuBar>
#include <QCloseEvent>

#include "burner.h"
#include "scrn_qt.h"
#include "inp_qt.h"
#include "menu_qt.h"

static void OnActivateApp(bool bActivate);
static void ScrnArtworkResized();
static bool bScrnMenuEnabled = true;
static void ScrnApplyWantedSize();
static void ScrnResizeGame(INT32 w, INT32 h);
static void ScrnSetMenuEnabled(bool bEnabled);
static QScreen* ScrnFullscreenScreen();

#include <QOpenGLFunctions>
#include <QMouseEvent>
#include <QCursor>

#define SCRN_PANEL_RESERVE		(48)

INT32 nWindowSize = 0;
INT32 nScreenSizeHor = 0, nScreenSizeVer = 0;
INT32 nScreenSize = 0;
TCHAR szPrevGames[SHOW_PREV_GAMES][64];
INT32 nSavestateSlot = 1;

static bool bScrnQuit = false;
static bool bScrnMouseExclusive = false;
static bool bScrnRepaint = false;
static QElapsedTimer ScrnSettleTimer;
static INT32 nScrnSwapInterval = -1;
static qreal fScrnInitDpr = 0.0;

static INT32 nScrnWantWidth = 0, nScrnWantHeight = 0;
static INT32 nScrnWantTries = 0;
static QElapsedTimer ScrnWantTimer;
#define SCRN_WANT_MS	1500

static void ScrnApplyWantedSize()
{
	if (nScrnWantTries <= 0 || !ScrnWantTimer.isValid() || ScrnWantTimer.elapsed() > SCRN_WANT_MS) {
		return;
	}
	QWindow* pTop = ScrnGetTopWindow();
	QWindow* pGame = ScrnGetWindow();
	if (pTop == NULL || pGame == NULL) {
		return;
	}
	if (pTop->windowStates() & (Qt::WindowFullScreen | Qt::WindowMaximized)) {
		return;
	}
	if (pGame->width() == nScrnWantWidth && pGame->height() == nScrnWantHeight) {
		return;
	}
	nScrnWantTries--;
	ScrnResizeGame(nScrnWantWidth, nScrnWantHeight);
}

void ScrnRequestQuit()
{
	bScrnQuit = true;
}

namespace {

class GameWindow : public QWindow
{
public:
	GameWindow()
	{
		setSurfaceType(QSurface::OpenGLSurface);
	}

protected:
	bool event(QEvent* pEvent) override
	{
		switch (pEvent->type()) {
			case QEvent::Close:
				bScrnQuit = true;
				pEvent->ignore();
				return true;
			case QEvent::UpdateRequest:
				bScrnRepaint = true;
				break;
			case QEvent::Enter:
			case QEvent::Leave:
				bLastMousePos = false;
				break;
			case QEvent::WindowStateChange:
				ScrnApplyWantedSize();
				break;
			case QEvent::DevicePixelRatioChange:
				if (devicePixelRatio() != fScrnInitDpr) {
					POST_INITIALISE_MESSAGE;
				}
				break;
			default:
				break;
		}
		return QWindow::event(pEvent);
	}

	void exposeEvent(QExposeEvent*) override
	{
		if (isExposed()) {
			bScrnRepaint = true;
			ScrnSettleTimer.start();
		}
	}

	void resizeEvent(QResizeEvent*) override
	{
		bScrnRepaint = true;
		ScrnSettleTimer.start();
		ScrnApplyWantedSize();
		ScrnArtworkResized();
	}

	void BurnerKeyCallback(QKeyEvent* pEvent, UINT8 nDown)
	{
		if (cBurnerKeyCallback == NULL || (nDown && (pEvent->modifiers() & Qt::AltModifier))) {
			return;
		}
		const UINT32 nScan = pEvent->nativeScanCode() & 0xFF;
		const QString szText = pEvent->text();
		if (szText.size() == 1 && szText.at(0).unicode() < 0x100) {
			nKeyChar[nScan] = (UINT8)szText.at(0).unicode();
		} else if (nDown) {
			nKeyChar[nScan] = 0;
		}
		if (nKeyChar[nScan]) {
			cBurnerKeyCallback(nKeyChar[nScan], (pEvent->modifiers() & Qt::ShiftModifier) ? 0xF0 : 0, nDown);
		}
	}

	UINT8 nKeyChar[256] = { 0 };

	void keyPressEvent(QKeyEvent* pEvent) override
	{
		if (!pEvent->isAutoRepeat()) {
			QtInputKeyEvent(pEvent->nativeScanCode(), true);
			nLuaKeyDown[HotkeyVKFromKey(pEvent->key(), pEvent->modifiers(), pEvent->nativeScanCode()) & 0xFF] = 1;
		}
		BurnerKeyCallback(pEvent, 1);
		RunHotkeyKeyDown(HotkeyVKFromKey(pEvent->key(), pEvent->modifiers(), pEvent->nativeScanCode()), HotkeyModsFromQt(pEvent->modifiers()), pEvent->isAutoRepeat());
	}

	void keyReleaseEvent(QKeyEvent* pEvent) override
	{
		if (!pEvent->isAutoRepeat()) {
			BurnerKeyCallback(pEvent, 0);
			nLuaKeyDown[HotkeyVKFromKey(pEvent->key(), pEvent->modifiers(), pEvent->nativeScanCode()) & 0xFF] = 0;
			QtInputKeyEvent(pEvent->nativeScanCode(), false);
			RunHotkeyKeyUp(HotkeyVKFromKey(pEvent->key(), pEvent->modifiers(), pEvent->nativeScanCode()));
		}
	}

	static int MouseButtonIndex(Qt::MouseButton nButton)
	{
		switch (nButton) {
			case Qt::LeftButton:	return 0;
			case Qt::RightButton:	return 1;
			case Qt::MiddleButton:	return 2;
			case Qt::BackButton:	return 3;
			case Qt::ForwardButton:	return 4;
			default:				return -1;
		}
	}

	void mouseMoveEvent(QMouseEvent* pEvent) override
	{
		if (bLeftDown && !bLeftDragged && !nVidFullscreen && !bScrnMenuEnabled && (pEvent->buttons() & Qt::LeftButton)
			&& (pEvent->globalPosition() - LeftPressPos).manhattanLength() >= QGuiApplication::styleHints()->startDragDistance()) {
			bLeftDragged = true;
			startSystemMove();
		}
		const QPointF Pos = pEvent->position() * devicePixelRatio();
		LuaMousePos = pEvent->position();
		QtInputMousePos((float)Pos.x(), (float)Pos.y());
		if (bLastMousePos) {
			QtInputMouseMove((float)(Pos.x() - LastMousePos.x()), (float)(Pos.y() - LastMousePos.y()));
		}
		LastMousePos = Pos;
		bLastMousePos = true;
	}

	void mousePressEvent(QMouseEvent* pEvent) override
	{
		QtInputMouseButton(MouseButtonIndex(pEvent->button()), true);
		if (pEvent->button() == Qt::LeftButton && !bScrnMouseExclusive) {
			bLeftDown = true;
			bLeftDragged = false;
			LeftPressPos = pEvent->globalPosition();
		}
	}

	void mouseDoubleClickEvent(QMouseEvent* pEvent) override
	{
		if (bScrnMouseExclusive) {
			return;
		}
		if (pEvent->button() == Qt::LeftButton) {
			nMenuClick++;
			if (bDrvOkay) {
				nVidFullscreen = !nVidFullscreen;
				POST_INITIALISE_MESSAGE;
			}
		} else if (pEvent->button() == Qt::RightButton) {
			bRightDoubleClick = true;
		}
	}

	void mouseReleaseEvent(QMouseEvent* pEvent) override
	{
		QtInputMouseButton(MouseButtonIndex(pEvent->button()), false);
		if (bScrnMouseExclusive) {
			bLeftDown = false;
			bRightDoubleClick = false;
			return;
		}
		if (pEvent->button() == Qt::RightButton) {
			if (nVidFullscreen) {
				if (bRightDoubleClick && bDrvOkay) {
					nVidFullscreen = 0;
					POST_INITIALISE_MESSAGE;
				}
			} else if (!bRightDoubleClick) {
				ScrnSetMenuEnabled(!bScrnMenuEnabled);
			}
			bRightDoubleClick = false;
		} else if (pEvent->button() == Qt::LeftButton) {
			const bool bClick = bLeftDown && !bLeftDragged;
			bLeftDown = false;
			if (bClick && (nVidFullscreen || !bScrnMenuEnabled)) {
				const INT32 nThisClick = ++nMenuClick;
				const QPoint Pos = pEvent->globalPosition().toPoint();
				QTimer::singleShot(QGuiApplication::styleHints()->mouseDoubleClickInterval(), this, [this, nThisClick, Pos] {
					if (nThisClick == nMenuClick && !bScrnMouseExclusive) {
						QtInputReleaseAll();
						MenuShowPopup(Pos);
					}
				});
			}
		}
	}

	void wheelEvent(QWheelEvent* pEvent) override
	{
		nWheelRem += pEvent->angleDelta().y();
		const int nSteps = nWheelRem / 120;
		if (nSteps) {
			nWheelRem -= nSteps * 120;
			QtInputMouseWheel(nSteps);
		}
	}

	QPointF LastMousePos;
	bool bLastMousePos = false;
	int nWheelRem = 0;
	bool bLeftDown = false, bLeftDragged = false, bRightDoubleClick = false;
	QPointF LeftPressPos;
	INT32 nMenuClick = 0;

	void focusOutEvent(QFocusEvent*) override
	{
		QtInputReleaseAll();
		memset(nLuaKeyDown, 0, sizeof(nLuaKeyDown));
	}

public:
	UINT8 nLuaKeyDown[256] = { 0 };
	QPointF LuaMousePos;
};

GameWindow* pScrnWindow = NULL;
QOpenGLContext* pScrnContext = NULL;

class ScrnMainWindow : public QMainWindow
{
protected:
	void closeEvent(QCloseEvent* pEvent) override
	{
		bScrnQuit = true;
		pEvent->ignore();
	}

	void resizeEvent(QResizeEvent* pEvent) override
	{
		QMainWindow::resizeEvent(pEvent);
		ScrnApplyWantedSize();
	}

	void changeEvent(QEvent* pEvent) override
	{
		QMainWindow::changeEvent(pEvent);
		if (pEvent->type() == QEvent::WindowStateChange) {
			ScrnApplyWantedSize();
		}
	}
};

class ScrnKeyForwarder : public QObject
{
protected:
	bool eventFilter(QObject* pObject, QEvent* pEvent) override
	{
		switch (pEvent->type()) {
			case QEvent::KeyPress:
			case QEvent::KeyRelease:
				if (pScrnWindow) {
					QCoreApplication::sendEvent(pScrnWindow, pEvent);
				}
				return true;
			case QEvent::FocusOut:
				QtInputReleaseAll();
				break;
			default:
				break;
		}
		return QObject::eventFilter(pObject, pEvent);
	}
};

ScrnMainWindow* pScrnMain = NULL;
QWidget* pScrnContainer = NULL;
ScrnKeyForwarder ScrnKeys;

bool ScrnWantMainWindow()
{
	return !nVidFullscreen && bScrnMenuEnabled;
}

}

QWindow* ScrnGetTopWindow()
{
	if (pScrnMain) {
		return pScrnMain->windowHandle();
	}
	return pScrnWindow;
}

namespace {
class SeeThroughPainter : public QObject
{
protected:
	bool eventFilter(QObject* pObject, QEvent* pEvent) override
	{
		if (pEvent->type() == QEvent::Paint) {
			QWidget* pWidget = static_cast<QWidget*>(pObject);
			QPainter Painter(pWidget);
			Painter.setCompositionMode(QPainter::CompositionMode_Source);
			Painter.fillRect(static_cast<QPaintEvent*>(pEvent)->rect(), pWidget->palette().color(QPalette::Window));
		}
		return QObject::eventFilter(pObject, pEvent);
	}
};
SeeThroughPainter ScrnSeeThroughPainter;
}

void ScrnPrepareDialog(QWidget* pDialog)
{
	if (pDialog == NULL) {
		return;
	}
	if (nVidFullscreen && !pDialog->testAttribute(Qt::WA_WState_Created)) {
		pDialog->setAttribute(Qt::WA_TranslucentBackground);
		QPalette Palette = pDialog->palette();
		const bool bMenu = pDialog->inherits("QMenu");
		for (QPalette::ColorRole nRole : { QPalette::Window, QPalette::Base, QPalette::Button, QPalette::AlternateBase }) {
			if (nRole != QPalette::Window && !bMenu) {
				continue;
			}
			QColor c = Palette.color(QPalette::Active, nRole);
			c.setAlpha(SCRN_SEE_THROUGH_ALPHA);
			Palette.setColor(QPalette::All, nRole, c);
		}
		pDialog->setPalette(Palette);
		if (!bMenu) {
			pDialog->installEventFilter(&ScrnSeeThroughPainter);
		}
	}
	pDialog->winId();
}

static void ScrnResizeGame(INT32 w, INT32 h)
{
	if (pScrnMain) {
		const INT32 nBar = pScrnMain->menuBar()->isVisible() ? pScrnMain->menuBar()->sizeHint().height() : 0;
		pScrnMain->resize(w, h + nBar);
	} else if (pScrnWindow) {
		pScrnWindow->resize(w, h);
	}
}

static void ScrnSetMenuEnabled(bool bEnabled)
{
	bScrnMenuEnabled = bEnabled;
	POST_INITIALISE_MESSAGE;
}

void ScrnShowMenu()
{
	if (pScrnWindow == NULL) {
		return;
	}
	if (!nVidFullscreen) {
		ScrnSetMenuEnabled(!bScrnMenuEnabled);
		return;
	}
	QtInputReleaseAll();
	MenuShowPopup(pScrnWindow->mapToGlobal(QPoint(pScrnWindow->width() / 4, pScrnWindow->height() / 4)));
}

QWindow* ScrnGetWindow()
{
	return pScrnWindow;
}

void QtVidWindowSize(INT32* pnWidth, INT32* pnHeight)
{
	*pnWidth = *pnHeight = 0;
	if (pScrnWindow) {
		const qreal fDpr = pScrnWindow->devicePixelRatio();
		*pnWidth = qRound(pScrnWindow->width() * fDpr);
		*pnHeight = qRound(pScrnWindow->height() * fDpr);
	}
}

QOpenGLContext* ScrnGetGLContext()
{
	return pScrnContext;
}

bool ScrnMakeCurrent()
{
	return pScrnWindow && pScrnContext && pScrnContext->makeCurrent(pScrnWindow);
}

bool ScrnQuitRequested()
{
	return bScrnQuit;
}

bool ScrnTakeRepaintRequest()
{
	bool bRet = bScrnRepaint;
	bScrnRepaint = false;
	if (bRet && pScrnWindow && (!bDrvOkay || bRunPause) && ScrnSettleTimer.isValid() && !ScrnSettleTimer.hasExpired(1000)) {
		pScrnWindow->requestUpdate();
	}
	return bRet;
}

void ScrnSettleRepaint()
{
	if (pScrnWindow) {
		ScrnSettleTimer.start();
		pScrnWindow->requestUpdate();
	}
}

static INT32 Gcd(INT32 a, INT32 b)
{
	while (b) {
		INT32 t = a % b;
		a = b;
		b = t;
	}
	return a;
}

static void ScrnMonitorCheck()
{
	if (!bMonitorAutoCheck) {
		return;
	}

	QScreen* pScreen = pScrnWindow ? pScrnWindow->screen() : QGuiApplication::primaryScreen();
	if (pScreen == NULL) {
		return;
	}

	const QSize Size = pScreen->size();
	INT32 nGcd = Gcd(Size.width(), Size.height());
	if (nGcd > 0) {
		nVidScrnAspectX = Size.width() / nGcd;
		nVidScrnAspectY = Size.height() / nGcd;
		nVidVerScrnAspectX = nVidScrnAspectX;
		nVidVerScrnAspectY = nVidScrnAspectY;
	}
}

INT32 ScrnInit()
{
	const INT32 nSwapInterval = (bVidVSync && !bVidVRR) ? 1 : 0;

	if (pScrnWindow && (nSwapInterval != nScrnSwapInterval || (pScrnMain != NULL) != ScrnWantMainWindow()
		|| (pScrnMain == NULL && pScrnWindow->flags().testFlag(Qt::FramelessWindowHint) == bScrnMenuEnabled))) {
		ScrnDestroy();
	}

	if (pScrnWindow == NULL) {
		QSurfaceFormat Format;
		Format.setRenderableType(QSurfaceFormat::DefaultRenderableType);
		{
			const char* p = getenv("FBNEO_GLES");
			if (p && *p && *p != '0') {
				Format.setRenderableType(QSurfaceFormat::OpenGLES);
				Format.setVersion(3, 0);
			}
		}
		Format.setDepthBufferSize(0);
		Format.setStencilBufferSize(0);
		Format.setAlphaBufferSize(0);
		Format.setSwapBehavior(QSurfaceFormat::DoubleBuffer);
		Format.setSwapInterval(nSwapInterval);
		nScrnSwapInterval = nSwapInterval;

		pScrnWindow = new GameWindow();
		if (ScrnWantMainWindow()) {
			pScrnMain = new ScrnMainWindow();
			MenuAttachBar(pScrnMain->menuBar());
			pScrnContainer = QWidget::createWindowContainer(pScrnWindow, pScrnMain);
			pScrnContainer->setFocusPolicy(Qt::StrongFocus);
			pScrnContainer->installEventFilter(&ScrnKeys);
			pScrnContainer->setMinimumSize(1, 1);
			pScrnMain->setCentralWidget(pScrnContainer);
		} else {
			pScrnWindow->setFlag(Qt::FramelessWindowHint, !bScrnMenuEnabled);
		}

		static bool bActivateConnected = false;
		if (!bActivateConnected) {
			bActivateConnected = true;
			QObject::connect(qGuiApp, &QGuiApplication::applicationStateChanged, [](Qt::ApplicationState nState) {
				OnActivateApp(nState == Qt::ApplicationActive);
			});
		}
		pScrnWindow->setFormat(Format);
		if (pScrnMain) {
			pScrnMain->winId();
		}
		pScrnWindow->create();

		static QMetaObject::Connection ScreenGeometry;
		auto WatchScreen = [](QScreen* pScreen) {
			QObject::disconnect(ScreenGeometry);
			ScreenGeometry = pScreen ? QObject::connect(pScreen, &QScreen::geometryChanged, pScrnWindow, [] { POST_INITIALISE_MESSAGE; }) : QMetaObject::Connection();
		};
		QObject::connect(pScrnWindow, &QWindow::screenChanged, [WatchScreen](QScreen* pScreen) {
			WatchScreen(pScreen);
			POST_INITIALISE_MESSAGE;
		});
		WatchScreen(pScrnWindow->screen());

		pScrnContext = new QOpenGLContext();
		pScrnContext->setFormat(Format);
		if (!pScrnContext->create()) {
			bprintf(PRINT_ERROR, _T("*** Couldn't create an OpenGL context.\n"));
			ScrnDestroy();
			return 1;
		}
	}

	ScrnMonitorCheck();
	ScrnTitle();
	fScrnInitDpr = pScrnWindow->devicePixelRatio();

	return 0;
}

INT32 ScrnExit()
{
	return 0;
}

void ScrnDestroy()
{
	delete pScrnContext;
	pScrnContext = NULL;
	if (pScrnMain) {
		delete pScrnMain;
		pScrnMain = NULL;
		pScrnContainer = NULL;
	} else {
		delete pScrnWindow;
	}
	pScrnWindow = NULL;
	nScrnSwapInterval = -1;
}

void ScrnShow()
{
	if (pScrnWindow == NULL) {
		return;
	}

	ScrnSettleRepaint();

	if (pScrnMain) {
		pScrnMain->showNormal();
		pScrnMain->activateWindow();
		pScrnContainer->setFocus();
		return;
	}

	if (nVidFullscreen) {
		QScreen* pScreen = ScrnFullscreenScreen();
		if (pScreen && pScrnWindow->screen() != pScreen) {
			pScrnWindow->setScreen(pScreen);
		}
		pScrnWindow->showFullScreen();
	} else {
		pScrnWindow->showNormal();
	}
	pScrnWindow->requestActivate();
}

INT32 ScrnTitle()
{
	if (pScrnWindow == NULL) {
		return 1;
	}

	TCHAR szText[1024];

	if (bDrvOkay) {
		_sntprintf(szText, 1024, _T(APP_TITLE) _T(" v%.20s") _T(SEPERATOR_1) _T("%s"), szAppBurnVer, BurnDrvGetFullNameLocalised());
	} else {
		_sntprintf(szText, 1024, _T(APP_TITLE) _T(" v%.20s") _T(SEPERATOR_1) _T("[%s]"), szAppBurnVer, _T("No game loaded"));
	}

	const QString szTitle = QString::fromUtf8(szText);
	if (pScrnMain) {
		pScrnMain->setWindowTitle(szTitle);
		if (pScrnMain->windowHandle()) {
			pScrnMain->windowHandle()->setTitle(szTitle);
		}
	} else {
		pScrnWindow->setTitle(szTitle);
	}

	return 0;
}

static INT32 nArtTargetW = 0, nArtTargetH = 0;

static bool ScrnGetArtworkTarget(INT32* pw, INT32* ph)
{
	if (!bDrvOkay || nBurnArtworkScale >= 0 || !BurnArtworkActive() || pScrnWindow == NULL) {
		return false;
	}

	const qreal fDpr = pScrnWindow->devicePixelRatio();
	INT32 w, h;
	if (nVidFullscreen && pScrnWindow->screen()) {
		w = (INT32)(pScrnWindow->screen()->geometry().width() * fDpr + 0.5);
		h = (INT32)(pScrnWindow->screen()->geometry().height() * fDpr + 0.5);
	} else {
		w = (INT32)(pScrnWindow->width() * fDpr + 0.5);
		h = (INT32)(pScrnWindow->height() * fDpr + 0.5);
	}

	if ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) && (nVidRotationAdjust & 1)) {
		INT32 t = w; w = h; h = t;
	}

	if (w < 16 || h < 16) {
		return false;
	}

	*pw = w;
	*ph = h;
	return true;
}

void ScrnSetArtworkTarget()
{
	INT32 w, h;
	if (ScrnGetArtworkTarget(&w, &h)) {
		nArtTargetW = w;
		nArtTargetH = h;
		BurnArtworkSetTargetSize(w, h);
	}
}

static void ScrnArtworkResized()
{
	static QTimer* pTimer = NULL;
	if (nBurnArtworkScale >= 0 || !bDrvOkay || !BurnArtworkActive()) {
		return;
	}
	if (pTimer == NULL) {
		pTimer = new QTimer();
		pTimer->setSingleShot(true);
		QObject::connect(pTimer, &QTimer::timeout, [] {
			INT32 w, h;
			if (nVidFullscreen) {
				return;
			}
			if (ScrnGetArtworkTarget(&w, &h) && (w != nArtTargetW || h != nArtTargetH)) {
				VidInit();
				if (bVidOkay && (bRunPause || !bDrvOkay)) {
					VidRedraw();
					VidPaint(0);
				}
			}
		});
	}
	pTimer->start(300);
}

INT32 ScrnSize()
{
	INT32 w, h;
	INT32 nScrnWidth, nScrnHeight;
	INT32 nWorkWidth, nWorkHeight;
	INT32 nBmapWidth = nVidImageWidth, nBmapHeight = nVidImageHeight;
	INT32 nGameAspectX = 4, nGameAspectY = 3;
	INT32 nMaxSize;

	if (pScrnWindow == NULL || nVidFullscreen) {
		return 1;
	}

	if (ScrnGetTopWindow() && (ScrnGetTopWindow()->windowStates() & Qt::WindowFullScreen)) {
		ScrnGetTopWindow()->showNormal();
	}

	QScreen* pScreen = pScrnWindow->screen();
	if (pScreen == NULL) {
		return 1;
	}
	const qreal fDpr = pScrnWindow->devicePixelRatio();
	const QRect ScreenRect = pScreen->geometry();
	const QRect WorkRect = pScreen->availableGeometry();

	if (bDrvOkay) {
		if ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) && (nVidRotationAdjust & 1)) {
			BurnDrvGetVisibleSize(&nBmapHeight, &nBmapWidth);
			BurnDrvGetAspect(&nGameAspectY, &nGameAspectX);
			BurnArtworkGetBaseSize(&nBmapHeight, &nBmapWidth);
		} else {
			BurnDrvGetVisibleSize(&nBmapWidth, &nBmapHeight);
			BurnDrvGetAspect(&nGameAspectX, &nGameAspectY);
			BurnArtworkGetBaseSize(&nBmapWidth, &nBmapHeight);
		}

		if (nBmapWidth <= 0 || nBmapHeight <= 0) {
			return 1;
		}
	}

	nScrnWidth = (INT32)(ScreenRect.width() * fDpr + 0.5);
	nScrnHeight = (INT32)(ScreenRect.height() * fDpr + 0.5);

	nWorkWidth = (INT32)(WorkRect.width() * fDpr + 0.5);
	nWorkHeight = (INT32)(WorkRect.height() * fDpr + 0.5);

	{
		const QMargins Frame = ScrnGetTopWindow() ? ScrnGetTopWindow()->frameMargins() : QMargins();
		nWorkWidth -= (INT32)((Frame.left() + Frame.right()) * fDpr + 0.5);
		nWorkHeight -= (INT32)((Frame.top() + Frame.bottom()) * fDpr + 0.5);
		if (pScrnMain) {
			nWorkHeight -= (INT32)(pScrnMain->menuBar()->sizeHint().height() * fDpr + 0.5);
		}
		if (WorkRect == ScreenRect) {
			nWorkHeight -= (INT32)(SCRN_PANEL_RESERVE * fDpr + 0.5);
		}
	}

	if (nWindowSize) {
		nMaxSize = nWindowSize;
		if (BurnArtworkActive() == false) {
			if (bDrvOkay && nWindowSize > 1 && nBmapWidth >= 400 && nBmapHeight >= 400) {
				bprintf(PRINT_NORMAL, _T("  * Game is double-sized to begin with.\n"));
				nMaxSize--;
			}
		}
	} else {
		if (nBmapWidth < nBmapHeight) {
			if (nWorkHeight <= 600) {
				nMaxSize = 1;
			} else {
				if (nWorkHeight <= 960) {
					nMaxSize = 2;
				} else {
					if (nWorkHeight <= 1280) {
						nMaxSize = 3;
					} else {
						nMaxSize = 4;
					}
				}
			}
		} else {
			if (nWorkWidth <= 640) {
				nMaxSize = 1;
			} else {
				if (nWorkWidth <= 1152) {
					nMaxSize = 2;
				} else {
					if (nWorkWidth <= 1600) {
						nMaxSize = 3;
					} else {
						nMaxSize = 4;
					}
				}
			}
		}
	}

	w = nWorkWidth;
	h = nWorkHeight;

	if (bVidIntegerScale) {
		if (nBmapHeight * nMaxSize < h) {
			h = nBmapHeight * nMaxSize;
		}
	} else
	if (bVidCorrectAspect || bVidFullStretch) {

		INT32 ww = w;
		INT32 hh = h;

		do {
			if (nBmapWidth < nBmapHeight && bVidScanRotate) {
				if (ww > nBmapWidth * nMaxSize) {
					ww = nBmapWidth * nMaxSize;
				}
				if (hh > (INT64)ww * nVidScrnAspectX * nGameAspectY * nScrnHeight / (nScrnWidth * nVidScrnAspectY * nGameAspectX)) {
					hh = (INT64)ww * nVidScrnAspectX * nGameAspectY * nScrnHeight / (nScrnWidth * nVidScrnAspectY * nGameAspectX);
				}
			} else {
				if (hh > nBmapHeight * nMaxSize) {
					hh = nBmapHeight * nMaxSize;
				}
				if (ww > (INT64)hh * nVidScrnAspectY * nGameAspectX * nScrnWidth / (nScrnHeight * nVidScrnAspectX * nGameAspectY)) {
					ww = (INT64)hh * nVidScrnAspectY * nGameAspectX * nScrnWidth / (nScrnHeight * nVidScrnAspectX * nGameAspectY);
				}
			}
		} while ((ww > w || hh > h) && nMaxSize-- > 1);
		w =	ww;
		h = hh;
	} else {
		while ((nBmapWidth * nMaxSize > w || nBmapHeight * nMaxSize > h) && nMaxSize > 1) {
			nMaxSize--;
		}

		if (w > nBmapWidth * nMaxSize || h > nBmapHeight * nMaxSize) {
			w = nBmapWidth * nMaxSize;
			h = nBmapHeight * nMaxSize;
		}
	}

	if (!bDrvOkay) {
		if (w < 304) w = 304;
		if (h < 224) h = 224;
	}

	RECT rect = { 0, 0, w, h };
	VidImageSize(&rect, nBmapWidth, nBmapHeight);
	w = rect.right - rect.left;
	h = rect.bottom - rect.top;

	nScrnWantWidth = (INT32)(w / fDpr + 0.5);
	nScrnWantHeight = (INT32)(h / fDpr + 0.5);
	nScrnWantTries = 3;
	ScrnWantTimer.start();
	ScrnResizeGame(nScrnWantWidth, nScrnWantHeight);

	return 0;
}


void ScrnPaintBlank()
{
	if (pScrnWindow == NULL || !pScrnWindow->isExposed() || !ScrnMakeCurrent()) {
		return;
	}
	QOpenGLFunctions* f = pScrnContext->functions();
	f->glBindFramebuffer(GL_FRAMEBUFFER, pScrnContext->defaultFramebufferObject());
	const qreal fDpr = pScrnWindow->devicePixelRatio();
	f->glViewport(0, 0, (INT32)(pScrnWindow->width() * fDpr), (INT32)(pScrnWindow->height() * fDpr));
	f->glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	f->glClear(GL_COLOR_BUFFER_BIT);
	pScrnContext->swapBuffers(pScrnWindow);
}

void SetPauseMode(bool bPause)
{
	bRunPause = bPause;
	bAltPause = bPause;

	if (bPause) {
		AudBlankSound();
		InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
	} else {
		GameInpCheckMouse();
	}
}

void PausedRedraw()
{
	if (bVidOkay && bRunPause && bDrvOkay) {
		INT16 *pBtemp = pBurnSoundOut;
		pBurnSoundOut = NULL;

		VidRedraw();
		VidPaint(0);

		pBurnSoundOut = pBtemp;
	}
}

void scrnSSUndo()
{
	if (bDrvOkay) {
		if (!StatedUNDO(nSavestateSlot)) {
			VidSNewShortMsg(_T("state undo"));
		} else {
			VidSNewShortMsg(_T("state: nothing to undo"));
		}
		PausedRedraw();
	}
}

INT32 bAutoPause = 1;

TCHAR szQtHorScreen[32] = _T("");
TCHAR szQtVerScreen[32] = _T("");

static QScreen* ScrnFullscreenScreen()
{
	const bool bVertical = bDrvOkay && (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL);
	const QString szName = QString::fromUtf8(bVertical ? szQtVerScreen : szQtHorScreen);
	if (!szName.isEmpty()) {
		for (QScreen* s : QGuiApplication::screens()) {
			if (s->name() == szName) {
				return s;
			}
		}
	}
	return QGuiApplication::primaryScreen();
}

int ChooseMonitorCreate()
{
	QDialog Dlg;
	Dlg.setWindowTitle(QStringLiteral("Choose Monitor for Full Screen"));
	ScrnPrepareDialog(&Dlg);
	if (Dlg.windowHandle() && pScrnWindow) {
		Dlg.windowHandle()->setTransientParent(ScrnGetTopWindow());
	}
	QComboBox* pHor = new QComboBox(&Dlg);
	QComboBox* pVer = new QComboBox(&Dlg);
	const QList<QScreen*> Screens = QGuiApplication::screens();
	for (QComboBox* p : { pHor, pVer }) {
		const QString szSaved = QString::fromUtf8((p == pHor) ? szQtHorScreen : szQtVerScreen);
		INT32 nSel = -1;
		for (qsizetype i = 0; i < Screens.size(); i++) {
			QScreen* s = Screens[i];
			QString szText = s->name();
			QString szModel = (s->manufacturer() + QLatin1Char(' ') + s->model()).trimmed();
			szModel.replace(QStringLiteral("Unknown"), QString());
			szModel = szModel.simplified();
			if (!szModel.isEmpty()) szText += QStringLiteral(" - ") + szModel;
			szText += QStringLiteral(" (%1x%2)").arg(qRound(s->size().width() * s->devicePixelRatio())).arg(qRound(s->size().height() * s->devicePixelRatio()));
			if (s == QGuiApplication::primaryScreen()) szText += QStringLiteral(" (default)");
			p->addItem(szText, s->name());
			if (s->name() == szSaved || (nSel < 0 && s == QGuiApplication::primaryScreen())) nSel = (INT32)i;
		}
		if (nSel >= 0) p->setCurrentIndex(nSel);
	}
	QPushButton* pOk = new QPushButton(QStringLiteral("OK"), &Dlg);
	QPushButton* pCancel = new QPushButton(QStringLiteral("Cancel"), &Dlg);
	pOk->setDefault(true);
	pCancel->setAutoDefault(false);
	QGridLayout* pGrid = new QGridLayout();
	pGrid->addWidget(new QLabel(QStringLiteral("Horizontal Games:"), &Dlg), 0, 0);
	pGrid->addWidget(pHor, 0, 1);
	pGrid->addWidget(new QLabel(QStringLiteral("Vertical Games:"), &Dlg), 1, 0);
	pGrid->addWidget(pVer, 1, 1);
	QHBoxLayout* pButtons = new QHBoxLayout();
	pButtons->addStretch(1);
	pButtons->addWidget(pCancel);
	pButtons->addWidget(pOk);
	QVBoxLayout* pLayout = new QVBoxLayout(&Dlg);
	pLayout->addLayout(pGrid);
	pLayout->addLayout(pButtons);
	QObject::connect(pOk, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.accept(); });
	QObject::connect(pCancel, &QPushButton::clicked, &Dlg, [&Dlg] { Dlg.reject(); });
	if (Dlg.exec() == QDialog::Accepted) {
		_tcsncpy(szQtHorScreen, pHor->currentData().toString().toUtf8().constData(), 31);
		szQtHorScreen[31] = 0;
		_tcsncpy(szQtVerScreen, pVer->currentData().toString().toUtf8().constData(), 31);
		szQtVerScreen[31] = 0;
	}
	return 0;
}

int QtLuaKeyDown(int nVK)
{
	switch (nVK) {
		case 0x01:	return (QGuiApplication::mouseButtons() & Qt::LeftButton) ? 1 : 0;
		case 0x02:	return (QGuiApplication::mouseButtons() & Qt::RightButton) ? 1 : 0;
		case 0x04:	return (QGuiApplication::mouseButtons() & Qt::MiddleButton) ? 1 : 0;
		case 0x10:	return (QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier) ? 1 : 0;
		case 0x11:	return (QGuiApplication::queryKeyboardModifiers() & Qt::ControlModifier) ? 1 : 0;
		case 0x12:	return (QGuiApplication::queryKeyboardModifiers() & Qt::AltModifier) ? 1 : 0;
	}
	if (pScrnWindow == NULL || nVK <= 0 || nVK > 0xFF) {
		return 0;
	}
	return pScrnWindow->nLuaKeyDown[nVK];
}

void QtLuaMouse(INT32* pX, INT32* pY, INT32* pW, INT32* pH)
{
	if (pScrnWindow == NULL) {
		return;
	}
	*pX = (INT32)pScrnWindow->LuaMousePos.x();
	*pY = (INT32)pScrnWindow->LuaMousePos.y();
	*pW = pScrnWindow->width();
	*pH = pScrnWindow->height();
}

bool ScrnHasFocus()
{
	return QGuiApplication::applicationState() == Qt::ApplicationActive;
}

static void OnActivateApp(bool bActivate)
{
	if (!kNetGame && bAutoPause && !bAltPause && !InpdIsOpen() && !bInpCheatDlgOpen && !bInpDIPSWDlgOpen && !MacroRecIsOpen()) {
		bRunPause = bActivate ? 0 : 1;
	}
	if (!bActivate && bRunPause) {
		AudBlankSound();
	}

	if (bActivate) {
		if (InpdIsOpen() || bInpCheatDlgOpen || bInpDIPSWDlgOpen || MacroRecIsOpen()) {
			InputSetCooperativeLevel(false, false);
		} else if (DbgIsOpen()) {
			InputSetCooperativeLevel(false, bAlwaysProcessKeyboardInput);
		} else {
			GameInpCheckMouse();
		}
	}
}

void QuitGame()
{
	AudBlankSound();

	if (nVidFullscreen) {
		nVidFullscreen = 0;
		VidExit();
	}
	if (bDrvOkay) {
		StopReplay();
		AviStop();
		DrvExit();
		bCheatsAllowed = true;

		ScrnSize();
		ScrnTitle();
		nBurnDrvActive = ~0U;

		POST_INITIALISE_MESSAGE;
	}
}

void UpdatePreviousGameList()
{
	INT32 nRecentIdenticalTo = -1;
	TCHAR szDatFile[MAX_PATH] = { 0 };

	for (INT32 x = 0; x < SHOW_PREV_GAMES; x++) {
		if(!_tcscmp(BurnDrvGetText(DRV_NAME), szPrevGames[x])) {
			if (NULL != pDataRomDesc) {
				if (!FindZipNameFromDats(szAppRomdataPath, szPrevGames[x], szDatFile))
					return;
			}
			nRecentIdenticalTo = x;
		}
	}

	TCHAR szTmp[SHOW_PREV_GAMES][64];
	for (INT32 x = 0; x < SHOW_PREV_GAMES; x++) {
		_tcscpy(szTmp[x], szPrevGames[x]);
	}

	switch (nRecentIdenticalTo) {
		case -1:
			for (INT32 i = 1; i < SHOW_PREV_GAMES; i++) {
				_tcscpy(szPrevGames[i], szTmp[i - 1]);
			}
			_tcsncpy(szPrevGames[0], BurnDrvGetText(DRV_NAME), 63);
			szPrevGames[0][63] = 0;
			break;
		default:
			for (INT32 i = 0; i <= nRecentIdenticalTo; i++) {
				_tcscpy(szPrevGames[i], szTmp[(i + nRecentIdenticalTo) % (nRecentIdenticalTo + 1)]);
			}
			break;
	}
}

static bool bSramLoad = true;

static INT32 RomdataGetDrvIndex(const TCHAR* pszDrvName)
{
	const UINT32 nOldDrvActive = nBurnDrvActive;

	for (UINT32 nDrvIndex = 0; nDrvIndex < nBurnDrvCount; nDrvIndex++) {
		nBurnDrvActive = nDrvIndex;
		if ((0 == _tcscmp(pszDrvName, BurnDrvGetText(DRV_NAME))) && (!(BurnDrvGetFlags() & BDF_BOARDROM))) {
			nBurnDrvActive = nOldDrvActive;
			return nDrvIndex;
		}
	}

	nBurnDrvActive = nOldDrvActive;
	return -1;
}

INT32 CDSystemGetDrvIndex(const TCHAR* pszDrvName)
{
	const UINT32 nOldDrvActive = nBurnDrvActive;
	INT32 nDrvIdx = BurnDrvGetIndex((char*)pszDrvName);

	if (nDrvIdx >= 0) {
		nBurnDrvActive = nDrvIdx;
		if (!BurnerDrvIsCDSystem()) nDrvIdx = -1;
	}

	nBurnDrvActive = nOldDrvActive;
	return nDrvIdx;
}

INT32 BurnerLoadDriver(TCHAR* pszDriverName)
{
	INT32 nDrvIdx = -1;
	bool bCurrentRD = (NULL != pDataRomDesc), bRDMode = false, bFinder = false;
	TCHAR szBackup[MAX_PATH] = { 0 }, szRDDatBackup[MAX_PATH] = { 0 };

	if (bCurrentRD) {
		_tcscpy(szBackup, szRomdataName);
		RomDataExit();
	}
	if ((bFinder = FindZipNameFromDats(szAppRomdataPath, pszDriverName, szRDDatBackup))) {
		if ((nDrvIdx = RomDataCheck(szRDDatBackup)) >= 0) {
			bRDMode = true;
		}
	}
	if (!bFinder || !bRDMode) {
		nDrvIdx = RomdataGetDrvIndex(pszDriverName);
	}
	if (nDrvIdx < 0)
		nDrvIdx = CDSystemGetDrvIndex(pszDriverName);
	if (nDrvIdx < 0) {
		if (bCurrentRD) {
			_tcscpy(szRomdataName, szBackup);
			RomDataInit();
		}
		return -1;
	}

	memset(szRomdataName, 0, sizeof(szRomdataName));
	if (bCurrentRD) {
		_tcscpy(szRomdataName, szBackup);
		RomDataInit();
	}

	QuitGame();

	if (bRDMode) {
		_tcscpy(szRomdataName, szRDDatBackup);
	}

	nBurnDrvActive = nDrvIdx;
	StopReplay();
	DrvInit(nDrvIdx, bSramLoad);
	bAltPause = 0;
	AudSoundPlay();
	UpdatePreviousGameList();
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}

	return 0;
}

INT32 RomDataLoadDriver(const TCHAR* pszSelDat)
{
	bool bRDMode = (NULL != pDataRomDesc);
	TCHAR szBackup[MAX_PATH] = { 0 };

	if (bRDMode) {
		_tcscpy(szBackup, szRomdataName);
		RomDataExit();
	}

	INT32 nDrvIdx = -1;

	if ((nDrvIdx = RomDataCheck(pszSelDat)) < 0) {
		if (bRDMode) {
			_tcscpy(szRomdataName, szBackup);
			RomDataInit();
		}
		return -1;
	}
	if (bRDMode) {
		_tcscpy(szRomdataName, szBackup);
		RomDataInit();
	}

	QuitGame();

	_tcscpy(szRomdataName, pszSelDat);

	nBurnDrvActive = nDrvIdx;
	StopReplay();
	DrvInit(nDrvIdx, bSramLoad);
	bAltPause = 0;
	AudSoundPlay();
	UpdatePreviousGameList();
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}

	return 0;
}

int StartFromReset(TCHAR* szDriverName, bool bLoadSram)
{
	if (!bDrvOkay || (szDriverName && _tcscmp(szDriverName, BurnDrvGetText(DRV_NAME)))) {
		if (szDriverName == NULL) {
			return 1;
		}
		bSramLoad = bLoadSram;
		BurnerLoadDriver(szDriverName);
		bSramLoad = true;
		return 1;
	}

	INT32 nOldDrvSelect = nBurnDrvActive;
	bool bRDMode = (NULL != pDataRomDesc);
	TCHAR szRDDatBackup[MAX_PATH] = { 0 };

	if (bRDMode) {
		_tcscpy(szRDDatBackup, szRomdataName);
	}

	DrvExit();

	if (bRDMode) {
		_tcscpy(szRomdataName, szRDDatBackup);
		nOldDrvSelect = BurnDrvGetIndex(RomdataGetDrvName());
	}

	nBurnDrvActive = nOldDrvSelect;
	StopReplay();

	DrvInit(nOldDrvSelect, bLoadSram);
	bAltPause = 0;
	AudSoundPlay();
	UpdatePreviousGameList();
	if (bVidAutoSwitchFull) {
		nVidFullscreen = 1;
		POST_INITIALISE_MESSAGE;
	}
	return 1;
}

void ScrnSetMouseExclusive(bool bExclusive)
{
	bScrnMouseExclusive = bExclusive;
	if (pScrnWindow) {
		if (bExclusive) {
			pScrnWindow->setCursor(Qt::BlankCursor);
		} else {
			pScrnWindow->unsetCursor();
		}
	}
}
