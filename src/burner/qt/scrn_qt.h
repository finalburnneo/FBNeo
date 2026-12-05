#pragma once

class QWindow;
class QWidget;
class QOpenGLContext;

#define SCRN_SEE_THROUGH_ALPHA	215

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
void ScrnPaintBlank();
