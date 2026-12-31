#pragma once

class QWindow;
class QWidget;
class QOpenGLContext;
class QIcon;

#define SCRN_SEE_THROUGH_ALPHA	215

QIcon QtAppIcon();
class QPixmap;
QPixmap QtCDImageIcon(INT32 nIcon, INT32 nSize);
QWindow* ScrnGetWindow();
void ScrnPrepareDialog(QWidget* pDialog);
QWindow* ScrnGetTopWindow();
QOpenGLContext* ScrnGetGLContext();
bool ScrnMakeCurrent();

void ScrnShow();
void ScrnDestroy();

bool ScrnQuitRequested();
void ScrnSetMouseExclusive(bool bExclusive);
void ScrnShowMenu();
void ScrnRequestQuit();
bool ScrnTakeRepaintRequest();
void ScrnSettleRepaint();
void ScrnPaintBlank();
