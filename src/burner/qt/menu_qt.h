#pragma once

class QPoint;
class QMenuBar;

void MenuShowPopup(const QPoint& GlobalPos);
void MenuAttachBar(QMenuBar* pBar);
bool MenuLoopActive();
void MenuExit();
