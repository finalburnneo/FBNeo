#pragma once

#include <stdint.h>

void QtInputKeyEvent(uint32_t nNativeScanCode, bool bDown);
void QtInputReleaseAll();
void QtInputMouseMove(float fDeviceDX, float fDeviceDY);
void QtInputMousePos(float fDeviceX, float fDeviceY);
void QtInputMouseButton(int nButton, bool bDown);
void QtInputMouseWheel(int nSteps);
void QtInputPollEvents();
void QtInputQuitWatch();
