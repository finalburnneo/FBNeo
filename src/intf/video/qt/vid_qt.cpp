#include <QWindow>
#include <QImage>
#include <QPainter>
#include <QFont>
#include <QScreen>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLExtraFunctions>

#include <utility>
#include "burner.h"
#include "vid_softfx.h"
#include "vid_support.h"
#include "scrn_qt.h"

#include <math.h>
#include <vector>
#include <QDir>

#define LIBRA_RUNTIME_OPENGL
#include "librashader_ld.h"

#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif

TCHAR szVidLibrashaderPreset[MAX_PATH] = _T("");
TCHAR szVidLibrashaderPresetMRU[LIBRA_PRESET_MRU_SIZE][MAX_PATH];

struct LibraParam {
	QByteArray szName, szDesc;
	float fValue, fMin, fMax, fStep, fDefault;
};
static std::vector<LibraParam> LibraParams;

static bool bQtGLReady = false;
static INT32 nGameWidth = 0, nGameHeight = 0;
static INT32 nRotateGame = 0;
static INT32 nGameImageWidth = 0, nGameImageHeight = 0;
static INT32 nPreScaleEffect = 0, nPreScaleZoom = 1;
static INT32 nTexImageWidth = 0, nTexImageHeight = 0;
static unsigned char* pConvBuffer = NULL;
static INT32 nConvPitch = 0;
static UINT32* pConv32 = NULL;
static bool bTextureValid = false;

static GLuint nTexture = 0;
static GLuint nPrevTexture = 0;
static INT32 nFramesUploaded = 0;
static GLuint nProgram = 0;
static GLuint nVAO = 0;
static GLuint nVBO = 0;
static GLint nTexLocation = -1;
static GLint nFlipLocation = -1;
static GLint nSwapLocation = -1;
static INT32 nQuadRotate = -1;
static bool bUploadBGRA = false;

static libra_instance_t Libra;
static bool bLibraLoaded = false;
static libra_gl_filter_chain_t pLibraChain = NULL;
static GLuint nLibraOutTex = 0;
static INT32 nLibraOutWidth = 0, nLibraOutHeight = 0;
static size_t nLibraFrameCount = 0;

static GLuint nVirtFBO = 0, nVirtTex = 0;
static INT32 nVirtWidth = 0, nVirtHeight = 0;
static GLuint nIdentVAO = 0, nIdentVBO = 0;

static TCHAR szShortMsg[32] = _T("");
static UINT32 nShortMsgRGB = 0xFFFF7F;
static UINT32 nShortMsgTimer = 0;
static INT32 nShortMsgPriority = 0;
static bool bShortMsgDirty = true;
static GLuint nOsdProgram = 0, nOsdTex = 0;
static GLint nOsdTexLocation = -1;
static INT32 nOsdWidth = 0, nOsdHeight = 0;
static qreal fOsdScale = 0.0;

static TCHAR szTinyMsg[64] = _T("");
static UINT32 nTinyMsgRGB = 0xFFFF7F;
static UINT32 nTinyMsgTimer = 0;
static INT32 nTinyMsgPriority = 0;
static bool bTinyMsgDirty = true;
static GLuint nTinyTex = 0;
static INT32 nTinyWidth = 0, nTinyHeight = 0;
static qreal fTinyScale = 0.0;
static TCHAR szJoyMsg[2][3][64];
static UINT32 nJoyMsgRGB[2] = { 0x404040, 0xFFFFFF };
static UINT32 nJoyMsgTimer = 0;
static bool bJoyMsgDirty = true;
static INT32 nJoyMsgPlayers = 0;
static GLuint nJoyTex = 0;
static INT32 nJoyWidth = 0, nJoyHeight = 0;
static qreal fJoyScale = 0.0;

INT32 nVidSDisplayStatus = 1;
static GLuint nStatusTex = 0;
static GLuint nBezelTex = 0;
static INT32 nBezelKey = -2;
static INT32 nStatusWidth = 0, nStatusHeight = 0;
static INT32 nPrevStatus = -1;
static qreal fStatusScale = 0.0;

static RECT LastDest = { 0, 0, 0, 0 };

static QOpenGLExtraFunctions* GL()
{
	return ScrnGetGLContext() ? ScrnGetGLContext()->extraFunctions() : NULL;
}


struct Size {
	UINT32 width, height;
};

struct Ratios {
	UINT32 x, y;
};

static UINT32 calculateRatio(UINT32 areaWidth, UINT32 areaHeight,
                      UINT32 imageWidth, UINT32 imageHeight)
{
    UINT32 areaSize, imageSize;

    if ((unsigned long long)areaHeight * imageWidth < (unsigned long long)areaWidth * imageHeight) {
        areaSize  = areaHeight;
        imageSize = imageHeight;
    }
    else {
        areaSize  = areaWidth;
        imageSize = imageWidth;
    }

    UINT32 ratio = areaSize / imageSize;

    if (ratio < 1) {
        ratio = 1;
    }

    return ratio;
}

static Ratios calculateRatios(UINT32 areaWidth, UINT32 areaHeight,
                              UINT32 imageWidth, UINT32 imageHeight,
                              double aspectX, double aspectY)
{
    struct Ratios ratios;

    if (imageWidth * aspectY == imageHeight * aspectX) {
        UINT32 ratio = calculateRatio(areaWidth, areaHeight, imageWidth, imageHeight);
        ratios.x = ratio;
        ratios.y = ratio;
        return ratios;
    }

    UINT32 maxRatioX = areaWidth  / imageWidth;
    UINT32 maxRatioY = areaHeight / imageHeight;
    UINT32 maxWidth  = imageWidth  * maxRatioX;
    UINT32 maxHeight = imageHeight * maxRatioY;

    double maxWidthAspectY  = (double)maxWidth  * aspectY;
    double maxHeightAspectX = (double)maxHeight * aspectX;

    UINT32 ratioX, ratioY;

    if (maxWidthAspectY == maxHeightAspectX) {
        ratioX = maxRatioX;
        ratioY = maxRatioY;
    }
    else {
        int maxAspectLessThanTarget = (maxWidthAspectY < maxHeightAspectX);

        UINT32 ratioA, maxSizeA, imageSizeB;
        double aspectA, aspectB;

        if (maxAspectLessThanTarget) {
            ratioA     = maxRatioX;
            maxSizeA   = maxWidth;
            imageSizeB = imageHeight;
            aspectA    = aspectX;
            aspectB    = aspectY;
        }
        else {
            ratioA     = maxRatioY;
            maxSizeA   = maxHeight;
            imageSizeB = imageWidth;
            aspectA    = aspectY;
            aspectB    = aspectX;
        }

        double ratioBFract = maxSizeA * aspectB / aspectA / imageSizeB;
        double ratioBFloor = floor(ratioBFract);
        double ratioBCeil  = ceil(ratioBFract);
        double parFloor = ratioBFloor / ratioA;
        double parCeil  = ratioBCeil  / ratioA;

        if (maxAspectLessThanTarget) {
            parFloor = 1.0 / parFloor;
            parCeil  = 1.0 / parCeil;
        }

        double commonFactor = imageWidth * aspectY / aspectX / imageHeight;
        double errorFloor   = fabs(1.0 - commonFactor * parFloor);
        double errorCeil    = fabs(1.0 - commonFactor * parCeil);

        UINT32 ratioB;

        if (fabs(errorFloor - errorCeil) < 0.001) {
            ratioB = (fabs((double)ratioA - ratioBFloor) < fabs((double)ratioA - ratioBCeil))
                   ? (UINT32)ratioBFloor
                   : (UINT32)ratioBCeil;
        }
        else {
            ratioB = (errorFloor < errorCeil)
                   ? (UINT32)ratioBFloor
                   : (UINT32)ratioBCeil;
        }

        if (maxAspectLessThanTarget) {
            ratioX = ratioA;
            ratioY = ratioB;
        }
        else {
            ratioX = ratioB;
            ratioY = ratioA;
        }
    }

    if (ratioX < 1) {
        ratioX = 1;
    }

    if (ratioY < 1) {
        ratioY = 1;
    }

    ratios.x = ratioX;
    ratios.y = ratioY;

    return ratios;
}

static Size calculateSize(UINT32 areaWidth, UINT32 areaHeight,
                          UINT32 imageWidth, UINT32 imageHeight)
{
    struct Size size;
    UINT32 ratio = calculateRatio(areaWidth, areaHeight, imageWidth, imageHeight);

    size.width  = imageWidth  * ratio;
    size.height = imageHeight * ratio;

    return size;
}

static Size calculateSizeCorrected(UINT32 areaWidth, UINT32 areaHeight,
                                   UINT32 imageWidth, UINT32 imageHeight,
                                   double aspectX, double aspectY)
{
    struct Size size;
    struct Ratios ratios = calculateRatios(areaWidth, areaHeight, imageWidth, imageHeight, aspectX, aspectY);

    size.width  = imageWidth  * ratios.x;
    size.height = imageHeight * ratios.y;

    return size;
}


static void QtGLScreenSize(INT32* pnWidth, INT32* pnHeight)
{
	*pnWidth = nVidScrnWidth;
	*pnHeight = nVidScrnHeight;
	if (*pnWidth <= 0 || *pnHeight <= 0) {
		*pnWidth = nVidScrnAspectX;
		*pnHeight = nVidScrnAspectY;
	}
}

static INT32 VidSScaleImage(RECT* pRect, INT32 nGameWidth, INT32 nGameHeight, bool bVertScanlines)
{
	float xm, ym;
	INT32 nScrnWidth, nScrnHeight;
	INT32 nScrnAspectX, nScrnAspectY;

	INT32 nGameAspectX = 4, nGameAspectY = 3;
	INT32 nWidth = pRect->right - pRect->left;
	INT32 nHeight = pRect->bottom - pRect->top;

	if (bVidFullStretch) {
		return 0;
	}

	nScrnAspectX = nVidScrnAspectX;
	nScrnAspectY = nVidScrnAspectY;

	if (bDrvOkay) {
		if ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) && (nVidRotationAdjust & 1)) {
			BurnDrvGetAspect(&nGameAspectY, &nGameAspectX);
		} else {
			BurnDrvGetAspect(&nGameAspectX, &nGameAspectY);
		}

		if ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) && nVidFullscreen && !(nVidRotationAdjust & 1)) {
			nScrnAspectX = nVidVerScrnAspectX;
			nScrnAspectY = nVidVerScrnAspectY;
		}
	}

	xm = (float)nWidth / nGameWidth;
	ym = (float)nHeight / nGameHeight;

	QtGLScreenSize(&nScrnWidth, &nScrnHeight);

	if (bVidIntegerScale) {
		if (bVidCorrectAspect) {
			Size reso = calculateSizeCorrected(nWidth, nHeight, nGameWidth, nGameHeight, nGameAspectX, nGameAspectY);
			nWidth = reso.width;
			nHeight = reso.height;
		} else {
			Size reso = calculateSize(nWidth, nHeight, nGameWidth, nGameHeight);
			nWidth = reso.width;
			nHeight = reso.height;
		}
	}
	else
	if (bVidCorrectAspect && bVidScanlines && ((ym >= 2 && xm) || (ym && xm >= 2 && bVertScanlines))) {
		float nWidthScratch, nHeightScratch;
		if (nGameWidth < nGameHeight && bVertScanlines) {
			float xmScratch = xm;
			do {
				nWidthScratch = nGameWidth * xmScratch;
				nHeightScratch = (INT64)nWidthScratch * nScrnAspectX * nGameAspectY * nScrnHeight / (nScrnWidth * nScrnAspectY * nGameAspectX);
				xmScratch--;
			} while (nHeightScratch > nHeight && xmScratch >= 2);
			if (nHeightScratch > nHeight) {
				if (nGameWidth < nGameHeight) {
					nWidth = (INT64)nHeight * nScrnAspectX * nGameAspectX * nScrnHeight / (nScrnWidth * nScrnAspectY * nGameAspectY);
				} else {
					nWidth = (INT64)nHeight * nScrnAspectY * nGameAspectX * nScrnWidth / (nScrnHeight * nScrnAspectX * nGameAspectY);
				}
			} else {
				nWidth = nWidthScratch;
				nHeight = nHeightScratch;
			}
		} else {
			float ymScratch = ym;
			do {
				nHeightScratch = nGameHeight * ymScratch;
				nWidthScratch = (INT64)nHeightScratch * nScrnAspectY * nGameAspectX * nScrnWidth / (nScrnHeight * nScrnAspectX * nGameAspectY);
				ymScratch--;
			} while (nWidthScratch > nWidth && ymScratch >= 2);
			if (nWidthScratch > nWidth) {
				if (nGameWidth < nGameHeight) {
					nHeight = (INT64)nWidth * nScrnAspectY * nGameAspectY * nScrnWidth / (nScrnHeight * nScrnAspectX * nGameAspectX);
				} else {
					nHeight = (INT64)nWidth * nScrnAspectX * nGameAspectY * nScrnHeight / (nScrnWidth * nScrnAspectY * nGameAspectX);
				}
			} else {
				nWidth = nWidthScratch;
				nHeight = nHeightScratch;
			}
		}
	} else {
		if (bVidCorrectAspect) {
			float nWidthScratch;
			nWidthScratch = (INT64)nHeight * nScrnAspectY * nGameAspectX * nScrnWidth / (nScrnHeight * nScrnAspectX * nGameAspectY);
			if (nWidthScratch > nWidth) {
				if (nGameWidth < nGameHeight) {
					nHeight = (INT64)nWidth * nScrnAspectY * nGameAspectY * nScrnWidth / (nScrnHeight * nScrnAspectX * nGameAspectX);
				} else {
					nHeight = (INT64)nWidth * nScrnAspectX * nGameAspectY * nScrnHeight / (nScrnWidth * nScrnAspectY * nGameAspectX);
				}
			} else {
				nWidth = nWidthScratch;
			}
		} else {
			if (xm && ym) {
				if (xm > ym) {
					xm = ym;
				} else {
					ym = xm;
				}
				nWidth = nGameWidth * xm;
				nHeight = nGameHeight * ym;
			} else {
				if (xm) {
					nWidth = nGameWidth * xm * nHeight / nGameHeight;
				} else {
					if (ym) {
						nHeight = nGameHeight * ym * nWidth / nGameWidth;
					}
				}
			}
		}
	}

	pRect->left = (pRect->right + pRect->left) / 2;
	pRect->left -= nWidth / 2;
	pRect->right = pRect->left + nWidth;

	pRect->top = (pRect->top + pRect->bottom) / 2;
	pRect->top -= nHeight / 2;
	pRect->bottom = pRect->top + nHeight;

	return 0;
}


static GLuint QtGLCompileShader(QOpenGLExtraFunctions* f, GLenum nType, const char* pSrc)
{
	GLuint nShader = f->glCreateShader(nType);
	f->glShaderSource(nShader, 1, &pSrc, NULL);
	f->glCompileShader(nShader);

	GLint nOk = 0;
	f->glGetShaderiv(nShader, GL_COMPILE_STATUS, &nOk);
	if (!nOk) {
		char szLog[1024] = "";
		f->glGetShaderInfoLog(nShader, sizeof(szLog), NULL, szLog);
		bprintf(PRINT_ERROR, _T("*** OpenGL: shader compile failed:\n%s\n"), szLog);
		f->glDeleteShader(nShader);
		return 0;
	}

	return nShader;
}

static INT32 QtGLCreateProgram(QOpenGLExtraFunctions* f)
{
	const bool bES = ScrnGetGLContext()->isOpenGLES();
	const char* szHeader = bES ? "#version 300 es\nprecision mediump float;\n" : "#version 140\n";

	QByteArray szVS = QByteArray(szHeader) +
		"in vec2 aPos;\n"
		"in vec2 aTex;\n"
		"out vec2 vTex;\n"
		"uniform float uFlipY;\n"
		"void main() {\n"
		"	gl_Position = vec4(aPos, 0.0, 1.0);\n"
		"	vTex = vec2(aTex.x, mix(aTex.y, 1.0 - aTex.y, uFlipY));\n"
		"}\n";

	bUploadBGRA = !bES;
	QByteArray szFS = QByteArray(szHeader) +
		"in vec2 vTex;\n"
		"out vec4 fragColor;\n"
		"uniform sampler2D uTex;\n" +
		QByteArray(bUploadBGRA ? "" : "uniform float uSwapRB;\n") +
		"void main() {\n" +
		QByteArray(bUploadBGRA ? "	fragColor = vec4(texture(uTex, vTex).rgb, 1.0);\n" : "	vec3 c = texture(uTex, vTex).rgb;\n	fragColor = vec4(mix(c, c.bgr, uSwapRB), 1.0);\n") +
		"}\n";

	GLuint nVS = QtGLCompileShader(f, GL_VERTEX_SHADER, szVS.constData());
	GLuint nFS = QtGLCompileShader(f, GL_FRAGMENT_SHADER, szFS.constData());
	if (nVS == 0 || nFS == 0) {
		if (nVS) f->glDeleteShader(nVS);
		if (nFS) f->glDeleteShader(nFS);
		return 1;
	}

	nProgram = f->glCreateProgram();
	f->glAttachShader(nProgram, nVS);
	f->glAttachShader(nProgram, nFS);
	f->glBindAttribLocation(nProgram, 0, "aPos");
	f->glBindAttribLocation(nProgram, 1, "aTex");
	f->glLinkProgram(nProgram);
	f->glDeleteShader(nVS);
	f->glDeleteShader(nFS);

	GLint nOk = 0;
	f->glGetProgramiv(nProgram, GL_LINK_STATUS, &nOk);
	if (!nOk) {
		char szLog[1024] = "";
		f->glGetProgramInfoLog(nProgram, sizeof(szLog), NULL, szLog);
		bprintf(PRINT_ERROR, _T("*** OpenGL: shader link failed:\n%s\n"), szLog);
		f->glDeleteProgram(nProgram);
		nProgram = 0;
		return 1;
	}

	nTexLocation = f->glGetUniformLocation(nProgram, "uTex");
	nFlipLocation = f->glGetUniformLocation(nProgram, "uFlipY");
	nSwapLocation = f->glGetUniformLocation(nProgram, "uSwapRB");

	return 0;
}

static void QtGLUpdateQuad(QOpenGLExtraFunctions* f)
{
	if (nQuadRotate == (nRotateGame & 3)) {
		return;
	}
	nQuadRotate = nRotateGame & 3;

	float x[4], y[4];
	switch (nRotateGame & 3) {
		case 0:
			x[0] = -1; y[0] =  1;  x[1] =  1; y[1] =  1;  x[2] = -1; y[2] = -1;  x[3] =  1; y[3] = -1;
			break;
		case 1:
			x[0] = -1; y[0] = -1;  x[1] = -1; y[1] =  1;  x[2] =  1; y[2] = -1;  x[3] =  1; y[3] =  1;
			break;
		case 2:
			x[0] =  1; y[0] = -1;  x[1] = -1; y[1] = -1;  x[2] =  1; y[2] =  1;  x[3] = -1; y[3] =  1;
			break;
		default:
			x[0] =  1; y[0] =  1;  x[1] =  1; y[1] = -1;  x[2] = -1; y[2] =  1;  x[3] = -1; y[3] = -1;
			break;
	}

	const GLfloat Quad[4 * 4] = {
		x[0], y[0], 0.0f, 0.0f,
		x[1], y[1], 1.0f, 0.0f,
		x[2], y[2], 0.0f, 1.0f,
		x[3], y[3], 1.0f, 1.0f,
	};

	f->glBindBuffer(GL_ARRAY_BUFFER, nVBO);
	f->glBufferData(GL_ARRAY_BUFFER, sizeof(Quad), Quad, GL_STATIC_DRAW);
}

static void QtGLLibraFree();

static void QtGLReleaseObjects()
{
	QOpenGLExtraFunctions* f = GL();
	if (f && ScrnMakeCurrent()) {
		QtGLLibraFree();
		if (nVirtFBO) f->glDeleteFramebuffers(1, &nVirtFBO);
		if (nVirtTex) f->glDeleteTextures(1, &nVirtTex);
		if (nIdentVBO) f->glDeleteBuffers(1, &nIdentVBO);
		if (nIdentVAO) f->glDeleteVertexArrays(1, &nIdentVAO);
		if (nTexture) f->glDeleteTextures(1, &nTexture);
		if (nPrevTexture) f->glDeleteTextures(1, &nPrevTexture);
		if (nVBO) f->glDeleteBuffers(1, &nVBO);
		if (nVAO) f->glDeleteVertexArrays(1, &nVAO);
		if (nProgram) f->glDeleteProgram(nProgram);
		if (nOsdTex) f->glDeleteTextures(1, &nOsdTex);
		if (nTinyTex) f->glDeleteTextures(1, &nTinyTex);
		if (nJoyTex) f->glDeleteTextures(1, &nJoyTex);
		if (nStatusTex) f->glDeleteTextures(1, &nStatusTex);
		if (nBezelTex) f->glDeleteTextures(1, &nBezelTex);
		if (nOsdProgram) f->glDeleteProgram(nOsdProgram);
	}
	nBezelTex = 0;
	nBezelKey = -2;
	nOsdTex = 0;
	nTinyTex = 0;
	nJoyTex = 0;
	nStatusTex = 0;
	nPrevStatus = -1;
	nOsdProgram = 0;
	nOsdTexLocation = -1;
	bShortMsgDirty = true;
	nVirtFBO = nVirtTex = 0;
	nVirtWidth = nVirtHeight = 0;
	nIdentVAO = nIdentVBO = 0;
	nTexture = 0;
	nPrevTexture = 0;
	nFramesUploaded = 0;
	nVBO = 0;
	nVAO = 0;
	nProgram = 0;
	nTexLocation = -1;
	nQuadRotate = -1;
}

static bool QtGLHasTexStorage()
{
	QOpenGLContext* pContext = ScrnGetGLContext();
	return pContext->isOpenGLES() ? (pContext->format().majorVersion() >= 3)
		: (pContext->format().version() >= qMakePair(4, 2) || pContext->hasExtension(QByteArrayLiteral("GL_ARB_texture_storage")));
}

static void QtGLAllocTexture(QOpenGLExtraFunctions* f, INT32 nWidth, INT32 nHeight)
{
	if (QtGLHasTexStorage()) {
		f->glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, nWidth, nHeight);
	} else {
		f->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, nWidth, nHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
	}
}

static INT32 QtGLImageInit(QOpenGLExtraFunctions* f)
{
	if (nRotateGame & 1) {
		nVidImageWidth = nGameHeight;
		nVidImageHeight = nGameWidth;
	} else {
		nVidImageWidth = nGameWidth;
		nVidImageHeight = nGameHeight;
	}

	nGameImageWidth = nVidImageWidth;
	nGameImageHeight = nVidImageHeight;

	if (nPreScaleEffect && (nGameImageWidth * nPreScaleZoom > 4096 || nGameImageHeight * nPreScaleZoom > 4096)) {
		bprintf(PRINT_NORMAL, _T("  * SoftFX disabled: the %i x %i image is too large to prescale.\n"), nGameImageWidth, nGameImageHeight);
		nPreScaleEffect = 0;
		nPreScaleZoom = 1;
	}

	nVidImageDepth = 32;
	if (bDrvOkay && nPreScaleEffect && VidSoftFXCheckDepth(nPreScaleEffect, 32) != 32) {
		nVidImageDepth = 16;
	}
	nVidImageBPP = (nVidImageDepth + 7) >> 3;
	nBurnBpp = nVidImageBPP;

	SetBurnHighCol(nVidImageDepth);

	if (VidSAllocVidImage()) {
		return 1;
	}

	const INT32 nZoom = nPreScaleEffect ? nPreScaleZoom : 1;
	nTexImageWidth = nGameImageWidth * nZoom;
	nTexImageHeight = nGameImageHeight * nZoom;

	GLint nMaxSize = 0;
	f->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &nMaxSize);
	if (nTexImageWidth > nMaxSize || nTexImageHeight > nMaxSize) {
		bprintf(PRINT_ERROR, _T("*** Required texture size (%ix%i) not supported by the GPU (max %i).\n"), nTexImageWidth, nTexImageHeight, nMaxSize);
		return 1;
	}

	if (nPreScaleEffect) {
		nConvPitch = nTexImageWidth * nVidImageBPP;
		pConvBuffer = (unsigned char*)calloc(nConvPitch, nTexImageHeight * 2 + 2);
		if (pConvBuffer == NULL) {
			return 1;
		}
		if (nVidImageDepth == 16) {
			pConv32 = (UINT32*)malloc((size_t)nTexImageWidth * nTexImageHeight * 4);
			if (pConv32 == NULL) {
				return 1;
			}
		}
	}

	const INT32 nCount = bVidMotionBlur ? 2 : 1;
	for (INT32 i = 0; i < nCount; i++) {
		GLuint* pTex = (i == 0) ? &nTexture : &nPrevTexture;
		f->glGenTextures(1, pTex);
		f->glBindTexture(GL_TEXTURE_2D, *pTex);
		QtGLAllocTexture(f, nTexImageWidth, nTexImageHeight);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		const GLint nFilter = bVidDX9Bilinear ? GL_LINEAR : GL_NEAREST;
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nFilter);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nFilter);
	}
	nFramesUploaded = 0;

	bTextureValid = false;

	return 0;
}



#ifndef GL_FRAMEBUFFER_SRGB
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#endif

static bool QtGLLibraCheck(libra_error_t nError, const char* szWhat)
{
	if (nError == NULL) {
		return true;
	}
	char* szMessage = NULL;
	if (Libra.error_write) Libra.error_write(nError, &szMessage);
	bprintf(PRINT_ERROR, _T("*** librashader: %s: %s\n"), szWhat, szMessage ? szMessage : "unknown error");
	if (szMessage && Libra.error_free_string) Libra.error_free_string(&szMessage);
	if (Libra.error_free) Libra.error_free(&nError);
	return false;
}

static const void* QtGLLibraLoader(const char* szName)
{
	QOpenGLContext* pContext = QOpenGLContext::currentContext();
	return pContext ? (const void*)pContext->getProcAddress(szName) : NULL;
}

static QByteArray QtGLLibraParamFile()
{
	QByteArray szPath(szVidLibrashaderPreset);
	qsizetype n = szPath.lastIndexOf('/');
	return QByteArray("config/shaders/") + ((n < 0) ? szPath : szPath.mid(n + 1)) + ".ini";
}

static void QtGLLibraLoadParams(libra_shader_preset_t* pPreset)
{
	FILE* fp = fopen(QtGLLibraParamFile().constData(), "rt");
	if (fp == NULL) {
		return;
	}

	char szLine[512];
	INT32 nCount = 0;
	while (fgets(szLine, sizeof(szLine), fp)) {
		char* pEq = strchr(szLine, '=');
		if (pEq == NULL || szLine[0] == '#') continue;
		*pEq = 0;
		const QByteArray szName = QByteArray(szLine).trimmed();
		bool bOk = false;
		const float fValue = (float)QByteArray(pEq + 1).trimmed().toDouble(&bOk);
		if (bOk && !szName.isEmpty() && Libra.preset_set_param(pPreset, szName.constData(), fValue) == NULL) {
			nCount++;
		}
	}
	fclose(fp);

	bprintf(PRINT_NORMAL, _T("  * Shader: %i parameter(s) from %s\n"), nCount, QtGLLibraParamFile().constData());
}

static void QtGLLibraFree()
{
	LibraParams.clear();
	if (pLibraChain) {
		Libra.gl_filter_chain_free(&pLibraChain);
		pLibraChain = NULL;
	}
	QOpenGLExtraFunctions* f = GL();
	if (f && nLibraOutTex) {
		f->glDeleteTextures(1, &nLibraOutTex);
	}
	nLibraOutTex = 0;
	nLibraOutWidth = nLibraOutHeight = 0;
}

static void QtGLLibraInit()
{
	if (szVidLibrashaderPreset[0] == 0) {
		return;
	}

	if (!bLibraLoaded) {
		bLibraLoaded = true;
		Libra = librashader_load_instance();
	}
	if (!Libra.instance_loaded) {
		bprintf(PRINT_ERROR, _T("*** Shader preset set, but librashader.so (ABI %i) couldn't be loaded - see docs/QT6_LIBRASHADER.md\n"), (INT32)LIBRASHADER_CURRENT_ABI);
		return;
	}

	QOpenGLContext* pContext = ScrnGetGLContext();
	const QSurfaceFormat Format = pContext->format();
	if (pContext->isOpenGLES() || Format.version() < qMakePair(3, 3)) {
		bprintf(PRINT_ERROR, _T("*** Shader presets need desktop OpenGL 3.3+ (this context: OpenGL %s%i.%i) - running without the shader\n"), pContext->isOpenGLES() ? _T("ES ") : _T(""), Format.majorVersion(), Format.minorVersion());
		bprintf(PRINT_ERROR, _T("    (Raspberry Pi 5: start with MESA_GL_VERSION_OVERRIDE=3.3 MESA_GLSL_VERSION_OVERRIDE=330 - see docs/QT6_LIBRASHADER.md)\n"));
		return;
	}

	libra_shader_preset_t pPreset = NULL;
	if (!QtGLLibraCheck(Libra.preset_create(szVidLibrashaderPreset, &pPreset), "loading the preset")) {
		bprintf(PRINT_ERROR, _T("    (%s)\n"), szVidLibrashaderPreset);
		return;
	}

	LibraParams.clear();
	{
		libra_preset_param_list_t List;
		memset(&List, 0, sizeof(List));
		if (Libra.preset_get_runtime_params(&pPreset, &List) == NULL) {
			for (uint64_t i = 0; i < List.length; i++) {
				const libra_preset_param_t& r = List.parameters[i];
				LibraParams.push_back({ QByteArray(r.name ? r.name : ""), QByteArray(r.description ? r.description : ""), r.initial, r.minimum, r.maximum, r.step, r.initial });
			}
			Libra.preset_free_runtime_params(List);
		}
	}

	QtGLLibraLoadParams(&pPreset);

	filter_chain_gl_opt_t Options;
	memset(&Options, 0, sizeof(Options));
	Options.version = LIBRASHADER_CURRENT_VERSION;
	INT32 nGLSL = Format.majorVersion() * 100 + Format.minorVersion() * 10;
	Options.glsl_version = (uint16_t)((nGLSL < 330) ? 330 : (nGLSL > 460) ? 460 : nGLSL);
	Options.use_dsa = (Format.version() >= qMakePair(4, 5));

	if (!QtGLLibraCheck(Libra.gl_filter_chain_create(&pPreset, QtGLLibraLoader, &Options, &pLibraChain), "creating the filter chain")) {
		if (pPreset) Libra.preset_free(&pPreset);
		pLibraChain = NULL;
		return;
	}
	if (pPreset) Libra.preset_free(&pPreset);

	for (LibraParam& r : LibraParams) {
		float fValue = r.fValue;
		if (Libra.gl_filter_chain_get_param(&pLibraChain, r.szName.constData(), &fValue) == NULL) {
			r.fValue = fValue;
		}
	}

	nLibraFrameCount = 0;
	bprintf(PRINT_NORMAL, _T("  * Shader: %s (librashader ABI %i, GLSL %i%s)\n"), szVidLibrashaderPreset, (INT32)LIBRASHADER_CURRENT_ABI, Options.glsl_version, Options.use_dsa ? _T(", DSA") : _T(""));
}

static bool QtGLLibraFrame(QOpenGLExtraFunctions* f, INT32 nWidth, INT32 nHeight)
{
	if (pLibraChain == NULL || nWidth <= 0 || nHeight <= 0) {
		return false;
	}

	if (nLibraOutTex == 0 || nWidth != nLibraOutWidth || nHeight != nLibraOutHeight) {
		if (nLibraOutTex) {
			f->glDeleteTextures(1, &nLibraOutTex);
		}
		f->glGenTextures(1, &nLibraOutTex);
		f->glBindTexture(GL_TEXTURE_2D, nLibraOutTex);
		QtGLAllocTexture(f, nWidth, nHeight);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
		nLibraOutWidth = nWidth;
		nLibraOutHeight = nHeight;
	}

	libra_image_gl_t Input = { (uint32_t)nTexture, (uint32_t)GL_RGBA8, (uint32_t)nTexImageWidth, (uint32_t)nTexImageHeight };
	libra_image_gl_t Output = { (uint32_t)nLibraOutTex, (uint32_t)GL_RGBA8, (uint32_t)nWidth, (uint32_t)nHeight };

	frame_gl_opt_t Frame;
	memset(&Frame, 0, sizeof(Frame));
	Frame.version = LIBRASHADER_CURRENT_VERSION;
	Frame.frame_direction = 1;
	Frame.total_subframes = 1;
	Frame.current_subframe = 1;
	Frame.frames_per_second = nBurnFPS / 100.0f;
	Frame.frametime_delta = (nBurnFPS > 0) ? (uint32_t)(100000 / nBurnFPS) : 16;
	if (bDrvOkay) {
		INT32 nAspectX = 4, nAspectY = 3;
		BurnDrvGetAspect(&nAspectX, &nAspectY);
		if (nRotateGame & 1) {
			INT32 n = nAspectX; nAspectX = nAspectY; nAspectY = n;
		}
		if (nAspectY > 0) Frame.aspect_ratio = (float)nAspectX / nAspectY;
	}

	const bool bOk = QtGLLibraCheck(Libra.gl_filter_chain_frame(&pLibraChain, nLibraFrameCount++, Input, Output, NULL, NULL, &Frame), "rendering a frame");
	if (!bOk) {
		QtGLLibraFree();
	}
	return bOk;
}

static bool QtGLMotionBlurBegin(QOpenGLExtraFunctions* f, GLint nFilter)
{
	if (!bVidMotionBlur || nPrevTexture == 0 || nFramesUploaded < 2 || pLibraChain) {
		return false;
	}
	f->glBindTexture(GL_TEXTURE_2D, nPrevTexture);
	if (nFilter >= 0) {
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nFilter);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nFilter);
	}
	f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	f->glEnable(GL_BLEND);
	f->glBlendColor(0.0f, 0.0f, 0.0f, 0.5f);
	f->glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
	f->glBindTexture(GL_TEXTURE_2D, nTexture);
	return true;
}

static bool QtGLPrescale(QOpenGLExtraFunctions* f, INT32 nWidth, INT32 nHeight)
{
	if (nVirtTex == 0 || nWidth != nVirtWidth || nHeight != nVirtHeight) {
		if (nVirtTex) f->glDeleteTextures(1, &nVirtTex);
		if (nVirtFBO == 0) f->glGenFramebuffers(1, &nVirtFBO);
		f->glGenTextures(1, &nVirtTex);
		f->glBindTexture(GL_TEXTURE_2D, nVirtTex);
		QtGLAllocTexture(f, nWidth, nHeight);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
		f->glBindFramebuffer(GL_FRAMEBUFFER, nVirtFBO);
		f->glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, nVirtTex, 0);
		if (f->glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
			bprintf(PRINT_ERROR, _T("*** OpenGL: couldn't create the %ix%i fullscreen resolution buffer\n"), nWidth, nHeight);
			f->glBindFramebuffer(GL_FRAMEBUFFER, ScrnGetGLContext()->defaultFramebufferObject());
			f->glDeleteTextures(1, &nVirtTex);
			nVirtTex = 0;
			return false;
		}
		nVirtWidth = nWidth;
		nVirtHeight = nHeight;
	}

	f->glBindFramebuffer(GL_FRAMEBUFFER, nVirtFBO);
	f->glViewport(0, 0, nWidth, nHeight);
	f->glUseProgram(nProgram);
	f->glActiveTexture(GL_TEXTURE0);
	f->glBindTexture(GL_TEXTURE_2D, nTexture);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	f->glUniform1i(nTexLocation, 0);
	f->glUniform1f(nFlipLocation, 0.0f);
	if (nSwapLocation >= 0) f->glUniform1f(nSwapLocation, 0.0f);
	f->glBindVertexArray(nIdentVAO);
	const bool bBlur = QtGLMotionBlurBegin(f, GL_NEAREST);
	f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	if (bBlur) f->glDisable(GL_BLEND);
	f->glBindVertexArray(0);
	const GLint nFilter = bVidDX9Bilinear ? GL_LINEAR : GL_NEAREST;
	if (nPrevTexture) {
		f->glBindTexture(GL_TEXTURE_2D, nPrevTexture);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nFilter);
		f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nFilter);
		f->glBindTexture(GL_TEXTURE_2D, nTexture);
	}
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nFilter);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nFilter);
	f->glBindFramebuffer(GL_FRAMEBUFFER, ScrnGetGLContext()->defaultFramebufferObject());
	return true;
}


static INT32 QtGLExit()
{
	bQtGLReady = false;
	bTextureValid = false;

	QtGLReleaseObjects();
	VidSoftFXExit();
	free(pConvBuffer);
	pConvBuffer = NULL;
	free(pConv32);
	pConv32 = NULL;
	VidSFreeVidImage();

	return 0;
}

static INT32 QtGLInit()
{
	if (ScrnGetWindow() == NULL || !ScrnMakeCurrent()) {
		return 1;
	}

	QOpenGLExtraFunctions* f = GL();
	QOpenGLContext* pContext = ScrnGetGLContext();

	{
		const QSurfaceFormat Format = pContext->format();
		const bool bOk = pContext->isOpenGLES() ? (Format.majorVersion() >= 3) : (Format.version() >= qMakePair(3, 1));
		if (!bOk) {
			bprintf(PRINT_ERROR, _T("*** OpenGL %s%i.%i is too old (need OpenGL 3.1 or OpenGL ES 3.0).\n"), pContext->isOpenGLES() ? _T("ES ") : _T(""), Format.majorVersion(), Format.minorVersion());
			return 1;
		}
		bprintf(PRINT_NORMAL, _T("  * OpenGL: %s / %s\n"), (const char*)f->glGetString(GL_VERSION), (const char*)f->glGetString(GL_RENDERER));
	}

	nGameWidth = nVidImageWidth;
	nGameHeight = nVidImageHeight;
	nRotateGame = 0;

	if (bDrvOkay) {
		BurnDrvGetVisibleSize(&nGameWidth, &nGameHeight);

		if (BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) {
			if (nVidRotationAdjust & 1) {
				INT32 n = nGameWidth;
				nGameWidth = nGameHeight;
				nGameHeight = n;
				nRotateGame |= (nVidRotationAdjust & 2);
			} else {
				nRotateGame |= 1;
			}
		}

		if (BurnDrvGetFlags() & BDF_ORIENTATION_FLIPPED) {
			nRotateGame ^= 2;
		}
	}

	{
		QScreen* pScreen = ScrnGetWindow()->screen();
		const qreal fDpr = ScrnGetWindow()->devicePixelRatio();
		nVidScrnWidth = pScreen ? (INT32)(pScreen->size().width() * fDpr) : 0;
		nVidScrnHeight = pScreen ? (INT32)(pScreen->size().height() * fDpr) : 0;
		nVidScrnDepth = 32;
	}

	nPreScaleEffect = 0;
	nPreScaleZoom = 1;
	if (bDrvOkay) {
		nPreScaleEffect = (INT32)(nVidBlitterOpt[nVidSelect] & 0xFF);
		nPreScaleZoom = VidSoftFXGetZoom(nPreScaleEffect);
		if (nPreScaleZoom < 1) {
			nPreScaleZoom = 1;
		}
	}

	if (QtGLImageInit(f) || QtGLCreateProgram(f)) {
		QtGLExit();
		return 1;
	}

	if (nPreScaleEffect) {
		if (VidSoftFXInit(nPreScaleEffect, 0)) {
			bprintf(PRINT_ERROR, _T("*** Couldn't initialise SoftFX.\n"));
			QtGLExit();
			return 1;
		}
	}

	f->glGenVertexArrays(1, &nVAO);
	f->glGenBuffers(1, &nVBO);
	f->glBindVertexArray(nVAO);
	f->glBindBuffer(GL_ARRAY_BUFFER, nVBO);
	f->glEnableVertexAttribArray(0);
	f->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (const void*)0);
	f->glEnableVertexAttribArray(1);
	f->glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (const void*)(2 * sizeof(GLfloat)));
	nQuadRotate = -1;
	QtGLUpdateQuad(f);
	f->glBindVertexArray(0);

	{
		static const GLfloat Ident[4 * 4] = {
			-1.0f,  1.0f, 0.0f, 0.0f,
			 1.0f,  1.0f, 1.0f, 0.0f,
			-1.0f, -1.0f, 0.0f, 1.0f,
			 1.0f, -1.0f, 1.0f, 1.0f,
		};
		f->glGenVertexArrays(1, &nIdentVAO);
		f->glGenBuffers(1, &nIdentVBO);
		f->glBindVertexArray(nIdentVAO);
		f->glBindBuffer(GL_ARRAY_BUFFER, nIdentVBO);
		f->glBufferData(GL_ARRAY_BUFFER, sizeof(Ident), Ident, GL_STATIC_DRAW);
		f->glEnableVertexAttribArray(0);
		f->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (const void*)0);
		f->glEnableVertexAttribArray(1);
		f->glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (const void*)(2 * sizeof(GLfloat)));
		f->glBindVertexArray(0);
	}

	QtGLLibraInit();

	bQtGLReady = true;

	bprintf(PRINT_NORMAL, _T("  * Video: %ix%i image (rotation %i), %ix%i screen\n"), nGameImageWidth, nGameImageHeight, nRotateGame, nVidScrnWidth, nVidScrnHeight);

	return 0;
}

static INT32 QtGLUploadImage()
{
	if (pVidImage == NULL || nTexture == 0) {
		return 1;
	}

	QOpenGLExtraFunctions* f = GL();

	if (nPrevTexture) {
		std::swap(nTexture, nPrevTexture);
		if (nFramesUploaded < 1000) nFramesUploaded++;
	}

	const unsigned char* ps = pVidImage + nVidImageLeft * nVidImageBPP;
	INT32 nRowLength = nVidImagePitch / nVidImageBPP;
	if (nPreScaleEffect && pConvBuffer) {
		VidFilterApplyEffect(pConvBuffer, nConvPitch);
		ps = pConvBuffer;
		nRowLength = nConvPitch / nVidImageBPP;
		if (nVidImageDepth == 16 && pConv32) {
			for (INT32 y = 0; y < nTexImageHeight; y++) {
				const UINT16* src = (const UINT16*)(pConvBuffer + y * nConvPitch);
				UINT32* d = pConv32 + y * nTexImageWidth;
				for (INT32 x = 0; x < nTexImageWidth; x++) {
					const UINT32 c = src[x];
					const UINT32 r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
					d[x] = 0xFF000000 | (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
				}
			}
			ps = (const unsigned char*)pConv32;
			nRowLength = nTexImageWidth;
		}
	}

	f->glBindTexture(GL_TEXTURE_2D, nTexture);
	f->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	f->glPixelStorei(GL_UNPACK_ROW_LENGTH, nRowLength);
	f->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, nTexImageWidth, nTexImageHeight, bUploadBGRA ? GL_BGRA : GL_RGBA, GL_UNSIGNED_BYTE, ps);
	f->glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

	bTextureValid = true;

	return 0;
}

static INT32 QtGLFrame(bool bRedraw)
{
	if (!bQtGLReady || pVidImage == NULL) {
		return 1;
	}

	VidFrameCallback(bRedraw);

	if (pVidImage == NULL) {
		return 0;
	}

	if (!ScrnMakeCurrent()) {
		return 1;
	}

	QtGLUploadImage();

	return 0;
}


static bool QtGLOsdProgram(QOpenGLExtraFunctions* f)
{
	if (nOsdProgram) {
		return true;
	}
	const bool bES = ScrnGetGLContext()->isOpenGLES();
	const char* szHeader = bES ? "#version 300 es\nprecision mediump float;\n" : "#version 140\n";
	const QByteArray szVS = QByteArray(szHeader) +
		"in vec2 aPos;\n"
		"in vec2 aTex;\n"
		"out vec2 vTex;\n"
		"void main() {\n"
		"	gl_Position = vec4(aPos, 0.0, 1.0);\n"
		"	vTex = aTex;\n"
		"}\n";
	const QByteArray szFS = QByteArray(szHeader) +
		"in vec2 vTex;\n"
		"out vec4 fragColor;\n"
		"uniform sampler2D uTex;\n"
		"void main() {\n"
		"	fragColor = texture(uTex, vTex);\n"
		"}\n";

	GLuint nVS = QtGLCompileShader(f, GL_VERTEX_SHADER, szVS.constData());
	GLuint nFS = QtGLCompileShader(f, GL_FRAGMENT_SHADER, szFS.constData());
	if (nVS == 0 || nFS == 0) {
		if (nVS) f->glDeleteShader(nVS);
		if (nFS) f->glDeleteShader(nFS);
		return false;
	}
	nOsdProgram = f->glCreateProgram();
	f->glAttachShader(nOsdProgram, nVS);
	f->glAttachShader(nOsdProgram, nFS);
	f->glBindAttribLocation(nOsdProgram, 0, "aPos");
	f->glBindAttribLocation(nOsdProgram, 1, "aTex");
	f->glLinkProgram(nOsdProgram);
	f->glDeleteShader(nVS);
	f->glDeleteShader(nFS);
	GLint nOk = 0;
	f->glGetProgramiv(nOsdProgram, GL_LINK_STATUS, &nOk);
	if (!nOk) {
		f->glDeleteProgram(nOsdProgram);
		nOsdProgram = 0;
		return false;
	}
	nOsdTexLocation = f->glGetUniformLocation(nOsdProgram, "uTex");
	return true;
}

static void QtGLOsdRender(QOpenGLExtraFunctions* f, qreal fScale)
{
	nOsdWidth = (INT32)(256 * fScale + 0.5);
	nOsdHeight = (INT32)(32 * fScale + 0.5);

	QImage Image(nOsdWidth, nOsdHeight, QImage::Format_RGBA8888_Premultiplied);
	Image.fill(Qt::transparent);
	{
		QPainter Painter(&Image);
		Painter.setRenderHint(QPainter::TextAntialiasing);
		QFont Font(QStringLiteral("sans-serif"));
		Font.setPixelSize((INT32)(20 * fScale + 0.5));
		Font.setWeight(QFont::DemiBold);
		Painter.setFont(Font);

		const QString szText = QString::fromUtf8(szShortMsg);
		const QRectF Box(0, 0, nOsdWidth - 2 * fScale, nOsdHeight);
		const qreal o = fScale;
		Painter.setPen(Qt::black);
		Painter.drawText(Box.translated(2 * o, 2 * o), Qt::AlignRight | Qt::AlignTop, szText);
		for (INT32 dy = -1; dy <= 1; dy++) {
			for (INT32 dx = -1; dx <= 1; dx++) {
				if (dx || dy) {
					Painter.drawText(Box.translated(dx * o, dy * o), Qt::AlignRight | Qt::AlignTop, szText);
				}
			}
		}
		Painter.setPen(QColor((nShortMsgRGB >> 16) & 0xFF, (nShortMsgRGB >> 8) & 0xFF, nShortMsgRGB & 0xFF));
		Painter.drawText(Box, Qt::AlignRight | Qt::AlignTop, szText);
	}

	if (nOsdTex == 0) {
		f->glGenTextures(1, &nOsdTex);
	}
	f->glBindTexture(GL_TEXTURE_2D, nOsdTex);
	f->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	f->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, nOsdWidth, nOsdHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, Image.constBits());
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

	fOsdScale = fScale;
	bShortMsgDirty = false;
}

static void QtGLOsdUpload(QOpenGLExtraFunctions* f, GLuint* pTex, const QImage& Image);
static void QtGLOsdBlit(QOpenGLExtraFunctions* f, GLuint nTex, INT32 x, INT32 y, INT32 w, INT32 h, INT32 nWinHeight);

static INT32 QtGLStatusBits()
{
	if (nVidSDisplayStatus == 0) {
		return 0;
	}
	INT32 nStat = 0;
	if (bRunPause) {
		nStat |= 1;
	}
	if (kNetGame) {
		nStat |= 2;
	}
	if (nReplayStatus == 1) {
		nStat |= 4;
	}
	if (nReplayStatus == 2) {
		nStat |= 8;
	}
	return nStat;
}

static INT32 QtGLStatusCount(INT32 nStat)
{
	INT32 n = 0;
	for (INT32 i = 0; i < 4; i++) {
		if (nStat & (1 << i)) n++;
	}
	return n;
}

static void QtGLStatusDraw(QOpenGLExtraFunctions* f, const RECT& Dest, INT32 nWinHeight, qreal fScale)
{
	const INT32 nStat = QtGLStatusBits();
	if (nStat == 0) {
		return;
	}
	if (nStat != nPrevStatus || nStatusTex == 0 || fScale != fStatusScale) {
		const INT32 nCount = QtGLStatusCount(nStat);
		const qreal fCell = 48 * fScale;
		nStatusWidth = (INT32)(fCell * nCount + 0.5);
		nStatusHeight = (INT32)(fCell + 0.5);
		QImage Image(nStatusWidth, nStatusHeight, QImage::Format_RGBA8888_Premultiplied);
		Image.fill(Qt::transparent);
		{
			QPainter Painter(&Image);
			Painter.setRenderHint(QPainter::Antialiasing);
			const qreal fSize = ((nReplayStatus == 1) ? 17 : 36) * fScale;
			const QColor Red(0xFF, 0x3F, 0x3F);
			Painter.setPen(QPen(QColor(0, 0, 0), 2 * fScale, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
			Painter.setBrush(Red);
			INT32 nCell = 0;
			for (INT32 i = 0; i < 4; i++) {
				if (!(nStat & (1 << i))) continue;
				const qreal x1 = (nCell + 1) * fCell - 2 * fScale, x0 = x1 - fSize, y0 = 2 * fScale, y1 = y0 + fSize;
				switch (i) {
					case 0: {
						const qreal w = fSize / 3;
						Painter.drawRect(QRectF(x0 + w * 0.25, y0, w, fSize));
						Painter.drawRect(QRectF(x1 - w * 1.25, y0, w, fSize));
						break;
					}
					case 1:
						Painter.drawEllipse(QRectF(x0, y0, fSize, fSize));
						break;
					case 2:
						Painter.drawEllipse(QRectF(x0 + fSize * 0.1, y0 + fSize * 0.1, fSize * 0.8, fSize * 0.8));
						break;
					case 3: {
						const QPointF Tri[3] = { QPointF(x0 + fSize * 0.15, y0), QPointF(x1 - fSize * 0.05, (y0 + y1) / 2), QPointF(x0 + fSize * 0.15, y1) };
						Painter.drawPolygon(Tri, 3);
						break;
					}
				}
				nCell++;
			}
		}
		QtGLOsdUpload(f, &nStatusTex, Image);
		nPrevStatus = nStat;
		fStatusScale = fScale;
	}
	const INT32 nRight = Dest.right - (INT32)(4 * fScale + 0.5);
	const INT32 nTop = Dest.top + (INT32)(4 * fScale + 0.5);
	QtGLOsdBlit(f, nStatusTex, nRight - nStatusWidth, nTop, nStatusWidth, nStatusHeight, nWinHeight);
}

static void QtGLOsdDraw(QOpenGLExtraFunctions* f, const RECT& Dest, INT32 nWinHeight, qreal fDpr)
{
	if (nFramesEmulated > nShortMsgTimer) {
		nShortMsgTimer = 0;
	}
	if (nShortMsgTimer == 0 || szShortMsg[0] == 0 || !QtGLOsdProgram(f)) {
		return;
	}

	const qreal fScale = (fDpr > 1.0) ? fDpr : 1.0;
	if (bShortMsgDirty || nOsdTex == 0 || fScale != fOsdScale) {
		QtGLOsdRender(f, fScale);
	}

	const INT32 nStatusCount = QtGLStatusCount(QtGLStatusBits());
	const INT32 nRight = Dest.right - (INT32)((8 + 48 * nStatusCount) * fScale + 0.5);
	const INT32 nTop = Dest.top + (INT32)(((nStatusCount ? 10 : 0) + 4) * fScale + 0.5);
	f->glViewport(nRight - nOsdWidth, nWinHeight - (nTop + nOsdHeight), nOsdWidth, nOsdHeight);

	f->glEnable(GL_BLEND);
	f->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	f->glUseProgram(nOsdProgram);
	f->glActiveTexture(GL_TEXTURE0);
	f->glBindTexture(GL_TEXTURE_2D, nOsdTex);
	f->glUniform1i(nOsdTexLocation, 0);
	f->glBindVertexArray(nIdentVAO);
	f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	f->glBindVertexArray(0);
	f->glDisable(GL_BLEND);
}

static void QtGLOsdUpload(QOpenGLExtraFunctions* f, GLuint* pTex, const QImage& Image)
{
	if (*pTex == 0) {
		f->glGenTextures(1, pTex);
	}
	f->glBindTexture(GL_TEXTURE_2D, *pTex);
	f->glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	f->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, Image.width(), Image.height(), 0, GL_RGBA, GL_UNSIGNED_BYTE, Image.constBits());
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

static void QtGLOsdBlit(QOpenGLExtraFunctions* f, GLuint nTex, INT32 x, INT32 y, INT32 w, INT32 h, INT32 nWinHeight)
{
	f->glViewport(x, nWinHeight - (y + h), w, h);
	f->glEnable(GL_BLEND);
	f->glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
	f->glUseProgram(nOsdProgram);
	f->glActiveTexture(GL_TEXTURE0);
	f->glBindTexture(GL_TEXTURE_2D, nTex);
	f->glUniform1i(nOsdTexLocation, 0);
	f->glBindVertexArray(nIdentVAO);
	f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
	f->glBindVertexArray(0);
	f->glDisable(GL_BLEND);
}

struct ScrnHwStruct { const char* system; UINT32 hw[5]; };
static const ScrnHwStruct scrn_gamehw_cfg[] = {
	{ "megadrive",	{ HARDWARE_SEGA_MEGADRIVE, 0 } },
	{ "pce",		{ HARDWARE_PCENGINE_PCENGINE, 0 } },
	{ "tg16",		{ HARDWARE_PCENGINE_TG16, 0 } },
	{ "sgx",		{ HARDWARE_PCENGINE_SGX, 0 } },
	{ "sg1000",		{ HARDWARE_SEGA_SG1000, 0 } },
	{ "coleco",		{ HARDWARE_COLECO, 0 } },
	{ "sms",		{ HARDWARE_SEGA_MASTER_SYSTEM, 0 } },
	{ "gamegear",	{ HARDWARE_SEGA_GAME_GEAR, 0 } },
	{ "msx",		{ HARDWARE_MSX, 0 } },
	{ "spectrum",	{ HARDWARE_SPECTRUM, 0 } },
	{ "nes",		{ HARDWARE_NES, 0 } },
	{ "fds",		{ HARDWARE_FDS, 0 } },
	{ "snes",		{ HARDWARE_SNES, 0 } },
	{ "gba",		{ HARDWARE_GBA, 0 } },
	{ "ngp",		{ HARDWARE_SNK_NGP, 0 } },
	{ "ngpc",		{ HARDWARE_SNK_NGP | 0x10000, 0 } },
	{ "channelf",	{ HARDWARE_CHANNELF, 0 } },
	{ "astrocade",	{ HARDWARE_ASTROHOME, 0 } },
	{ "atari2600",	{ HARDWARE_ATARI2600, 0 } },
	{ "32x",		{ HARDWARE_SEGA_32X, 0 } },
	{ "cps1",		{ HARDWARE_CAPCOM_CPS1, HARDWARE_CAPCOM_CPS1_QSOUND, HARDWARE_CAPCOM_CPS1_GENERIC, HARDWARE_CAPCOM_CPSCHANGER, 0 } },
	{ "cps2",		{ HARDWARE_CAPCOM_CPS2, 0 } },
	{ "cps3",		{ HARDWARE_CAPCOM_CPS3, 0 } },
	{ "pgm",		{ HARDWARE_IGS_PGM, 0 } },
	{ "pgm2",		{ HARDWARE_IGS_PGM2, 0 } },
	{ "neogeo",		{ HARDWARE_SNK_NEOGEO, HARDWARE_SNK_MVS, HARDWARE_SNK_DEDICATED_PCB, 0 } },
	{ "neogeocd",	{ HARDWARE_SNK_NEOCD, 0 } },
	{ "pcecd",		{ HARDWARE_PCENGINE_PCE_CD, 0 } },
	{ "segacd",		{ HARDWARE_SEGA_MEGACD, 0 } },
	{ "psx",		{ HARDWARE_SONY_PSX_CONSOLE, 0 } },
	{ "arcade",		{ ~0U, 0 } },
	{ NULL, { 0 } }
};

static const char* ScrnGetHWString(UINT32 nHWCode)
{
	UINT32 nHWOrig = nHWCode;
	nHWCode &= HARDWARE_PUBLIC_MASK;

	if (nHWOrig == (UINT32)HARDWARE_SNK_NGPC) {
		nHWCode = HARDWARE_SNK_NGP | 0x10000;
	}

	for (INT32 i = 0; scrn_gamehw_cfg[i].system != NULL; i++) {
		for (INT32 hw = 0; scrn_gamehw_cfg[i].hw[hw] != 0; hw++) {
			if (scrn_gamehw_cfg[i].hw[hw] == nHWCode || scrn_gamehw_cfg[i].hw[hw] == ~0U) {
				return scrn_gamehw_cfg[i].system;
			}
		}
	}
	return NULL;
}

static QImage QtGLBezelFind()
{
	QStringList Names;
	Names << QString::fromUtf8(BurnDrvGetTextA(DRV_NAME));
	if (BurnDrvGetTextA(DRV_PARENT)) Names << QString::fromUtf8(BurnDrvGetTextA(DRV_PARENT));
	if (const char* pszHw = ScrnGetHWString(BurnDrvGetHardwareCode())) {
		Names << QString::fromUtf8(pszHw) + ((BurnDrvGetFlags() & BDF_ORIENTATION_VERTICAL) ? QStringLiteral("_v") : QString());
	}

	QImage Image;
	for (const QString& szName : Names) {
		const QString szFile = QStringLiteral("support/bezel/") + szName + QStringLiteral(".png");
		if (QFileInfo::exists(szFile) && Image.load(szFile)) {
			bprintf(0, _T("Loading bezel \"%s\"\n"), szFile.toUtf8().constData());
			return Image;
		}
	}
	if (QFileInfo::exists(QStringLiteral("support/bezel/bezel.zip"))) {
		char szZip[] = "support/bezel/bezel";
		for (const QString& szName : Names) {
			const QByteArray szImage = (QStringLiteral("bezel/") + szName + QStringLiteral(".png")).toUtf8();
			void* pBuf = NULL;
			INT32 nLen = 0;
			if (ZipLoadOneFile(szZip, szImage.constData(), &pBuf, &nLen) == 0 && pBuf) {
				const bool bOk = Image.loadFromData((const uchar*)pBuf, (uint)nLen, "PNG");
				free(pBuf);
				if (bOk) {
					bprintf(0, _T("Loading bezel \"%s\"\n"), szImage.constData());
					return Image;
				}
			}
		}
	}
	return QImage();
}

static void QtGLBezelDraw(QOpenGLExtraFunctions* f, INT32 nWinWidth, INT32 nWinHeight)
{
	const INT32 nKey = (bDrvOkay && !nVidFullscreen) ? (INT32)nBurnDrvActive : -1;
	if (nKey != nBezelKey) {
		nBezelKey = nKey;
		if (nBezelTex) {
			f->glDeleteTextures(1, &nBezelTex);
			nBezelTex = 0;
		}
		if (nKey >= 0) {
			const QImage Image = QtGLBezelFind();
			if (!Image.isNull()) {
				QtGLOsdUpload(f, &nBezelTex, Image.convertToFormat(QImage::Format_RGBA8888_Premultiplied));
				f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
				f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			}
		}
	}
	if (nBezelTex && QtGLOsdProgram(f)) {
		QtGLOsdBlit(f, nBezelTex, 0, 0, nWinWidth, nWinHeight, nWinHeight);
	}
}

static void QtGLOsdTinyDraw(QOpenGLExtraFunctions* f, const RECT& Dest, INT32 nWinHeight, qreal fScale)
{
	if (nFramesEmulated > nTinyMsgTimer) {
		nTinyMsgTimer = 0;
	}
	if (nTinyMsgTimer == 0 || szTinyMsg[0] == 0) {
		return;
	}
	if (bTinyMsgDirty || nTinyTex == 0 || fScale != fTinyScale) {
		nTinyWidth = (INT32)(300 * fScale + 0.5);
		nTinyHeight = (INT32)(20 * fScale + 0.5);
		QImage Image(nTinyWidth, nTinyHeight, QImage::Format_RGBA8888_Premultiplied);
		Image.fill(Qt::transparent);
		{
			QPainter Painter(&Image);
			Painter.setRenderHint(QPainter::TextAntialiasing);
			QFont Font(QStringLiteral("sans-serif"));
			Font.setPixelSize((INT32)(11 * fScale + 0.5));
			Font.setWeight(QFont::DemiBold);
			Painter.setFont(Font);
			const QString szText = QString::fromUtf8(szTinyMsg);
			const QRectF Box(0, 0, nTinyWidth - fScale, nTinyHeight - fScale);
			Painter.setPen(Qt::black);
			Painter.drawText(Box.translated(fScale, fScale), Qt::AlignRight | Qt::AlignBottom, szText);
			Painter.setPen(QColor((nTinyMsgRGB >> 16) & 0xFF, (nTinyMsgRGB >> 8) & 0xFF, nTinyMsgRGB & 0xFF));
			Painter.drawText(Box, Qt::AlignRight | Qt::AlignBottom, szText);
		}
		QtGLOsdUpload(f, &nTinyTex, Image);
		fTinyScale = fScale;
		bTinyMsgDirty = false;
	}
	const INT32 nRight = Dest.right - (INT32)(8 * fScale + 0.5);
	const INT32 nBottom = Dest.bottom - (INT32)(4 * fScale + 0.5);
	QtGLOsdBlit(f, nTinyTex, nRight - nTinyWidth, nBottom - nTinyHeight, nTinyWidth, nTinyHeight, nWinHeight);
}

static void QtGLOsdJoyDraw(QOpenGLExtraFunctions* f, const RECT& Dest, INT32 nWinHeight, qreal fScale)
{
	if (nFramesEmulated > nJoyMsgTimer) {
		nJoyMsgTimer = 0;
	}
	if (nVidSDisplayStatus == 0 || nJoyMsgTimer == 0) {
		return;
	}
	if (bJoyMsgDirty || nJoyTex == 0 || fScale != fJoyScale) {
		nJoyWidth = (INT32)(300 * fScale + 0.5);
		nJoyHeight = (INT32)(64 * fScale + 0.5);
		QImage Image(nJoyWidth, nJoyHeight, QImage::Format_RGBA8888_Premultiplied);
		Image.fill(Qt::transparent);
		{
			QPainter Painter(&Image);
			Painter.scale(fScale, fScale);
			for (INT32 nPlayer = 0; nPlayer < 2; nPlayer++) {
				if (nJoyMsgPlayers & (0x10 << nPlayer)) {
					const QRect Box(10 + nPlayer * 120, 0, 88, 40);
					Painter.fillRect(Box, QColor(0x08, 0x22, 0xcf, 0x6f));
					const QColor Outline(0, 0, 0, 0xaf);
					Painter.fillRect(Box.left(), Box.top(), Box.width(), 1, Outline);
					Painter.fillRect(Box.left(), Box.bottom(), Box.width(), 1, Outline);
					Painter.fillRect(Box.left(), Box.top() + 1, 1, Box.height() - 2, Outline);
					Painter.fillRect(Box.right(), Box.top() + 1, 1, Box.height() - 2, Outline);
				}
			}
			Painter.setRenderHint(QPainter::TextAntialiasing);
			QFont Font(QStringLiteral("monospace"));
			Font.setStyleHint(QFont::Monospace);
			Font.setPixelSize(19);
			Font.setWeight(QFont::DemiBold);
			Painter.setFont(Font);
			const QFontMetricsF Metrics(Font);
			const QPointF Outline[4] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
			for (INT32 nLine = 0; nLine < 3; nLine++) {
				for (INT32 nLayer = 0; nLayer < 2; nLayer++) {
					if (szJoyMsg[nLayer][nLine][0] == 0) continue;
					const QString szText = QString::fromUtf8(szJoyMsg[nLayer][nLine]);
					if (szText.trimmed().isEmpty()) continue;
					const QPointF Pos(0, 4 + nLine * 8 + Metrics.ascent());
					Painter.setPen(Qt::black);
					for (const QPointF& Offset : Outline) {
						Painter.drawText(Pos + Offset, szText);
					}
					const UINT32 nRGB = nLayer ? nJoyMsgRGB[1] : 0x404040;
					Painter.setPen(QColor((nRGB >> 16) & 0xFF, (nRGB >> 8) & 0xFF, nRGB & 0xFF, nLayer ? 0xff : 0x9f));
					Painter.drawText(Pos, szText);
				}
			}
		}
		QtGLOsdUpload(f, &nJoyTex, Image);
		fJoyScale = fScale;
		bJoyMsgDirty = false;
	}
	f->glEnable(GL_SCISSOR_TEST);
	f->glScissor(Dest.left, nWinHeight - Dest.bottom, Dest.right - Dest.left, Dest.bottom - Dest.top);
	QtGLOsdBlit(f, nJoyTex, Dest.left, Dest.bottom - nJoyHeight, nJoyWidth, nJoyHeight, nWinHeight);
	f->glDisable(GL_SCISSOR_TEST);
}

static INT32 QtGLPaint(INT32 )
{
	if (!bQtGLReady || ScrnGetWindow() == NULL || !ScrnGetWindow()->isExposed()) {
		return 1;
	}
	if (ScrnGetWindow()->width() <= 0 || ScrnGetWindow()->height() <= 0) {
		return 1;
	}

	if (!ScrnMakeCurrent()) {
		return 1;
	}

	QOpenGLExtraFunctions* f = GL();

	if (!bTextureValid && pVidImage) {
		QtGLUploadImage();
	}

	QWindow* pWindow = ScrnGetWindow();
	const qreal fDpr = pWindow->devicePixelRatio();
	const INT32 nWinWidth = (INT32)(pWindow->width() * fDpr + 0.5);
	const INT32 nWinHeight = (INT32)(pWindow->height() * fDpr + 0.5);
	if (nWinWidth <= 0 || nWinHeight <= 0) {
		return 1;
	}

	RECT Dest = { 0, 0, nWinWidth, nWinHeight };
	if (nPreScaleEffect && (nVidBlitterOpt[nVidSelect] & 0x0100)) {
		VidSoftFXScale(&Dest, nGameWidth, nGameHeight);
	} else {
		VidSScaleImage(&Dest, nGameWidth, nGameHeight, bVidScanRotate);
	}
	LastDest = Dest;

	const INT32 nVirtual = nVidFullscreen ? (bVidArcaderes ? 1 : nScreenSize) : 0;

	f->glBindFramebuffer(GL_FRAMEBUFFER, ScrnGetGLContext()->defaultFramebufferObject());
	f->glViewport(0, 0, nWinWidth, nWinHeight);
	f->glDisable(GL_SCISSOR_TEST);
	f->glDisable(GL_BLEND);
	if (!bDrvOkay) {
		extern unsigned int nQtSplashBorderColour;
		f->glClearColor(((nQtSplashBorderColour >> 16) & 0xFF) / 255.0f, ((nQtSplashBorderColour >> 8) & 0xFF) / 255.0f, (nQtSplashBorderColour & 0xFF) / 255.0f, 1.0f);
	} else {
		f->glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	}
	f->glClear(GL_COLOR_BUFFER_BIT);
	QtGLBezelDraw(f, nWinWidth, nWinHeight);

	if (bTextureValid && Dest.right > Dest.left && Dest.bottom > Dest.top) {
		GLuint nDrawTexture = nTexture;
		float fFlipY = 0.0f;

		GLint nDrawFilter = -1;

		if (pLibraChain) {
			const INT32 nOutWidth = (nRotateGame & 1) ? (Dest.bottom - Dest.top) : (Dest.right - Dest.left);
			const INT32 nOutHeight = (nRotateGame & 1) ? (Dest.right - Dest.left) : (Dest.bottom - Dest.top);
			if (QtGLLibraFrame(f, nOutWidth, nOutHeight)) {
				nDrawTexture = nLibraOutTex;
				fFlipY = 0.0f;
				nDrawFilter = GL_NEAREST;
			}
			f->glBindFramebuffer(GL_FRAMEBUFFER, ScrnGetGLContext()->defaultFramebufferObject());
			f->glBindSampler(0, 0);
			f->glDisable(GL_SCISSOR_TEST);
			f->glDisable(GL_BLEND);
			if (!ScrnGetGLContext()->isOpenGLES()) {
				f->glDisable(GL_FRAMEBUFFER_SRGB);
			}
		} else if (nVirtual > 1) {
			if (QtGLPrescale(f, nGameImageWidth * nVirtual, nGameImageHeight * nVirtual)) {
				nDrawTexture = nVirtTex;
				fFlipY = 1.0f;
				nDrawFilter = bVidDX9Bilinear ? GL_LINEAR : GL_NEAREST;
			}
		}

		f->glViewport(Dest.left, nWinHeight - Dest.bottom, Dest.right - Dest.left, Dest.bottom - Dest.top);

		f->glUseProgram(nProgram);
		f->glActiveTexture(GL_TEXTURE0);
		f->glBindTexture(GL_TEXTURE_2D, nDrawTexture);
		if (nDrawFilter >= 0) {
			f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, nDrawFilter);
			f->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, nDrawFilter);
		}
		f->glUniform1i(nTexLocation, 0);
		f->glUniform1f(nFlipLocation, fFlipY);
		if (nSwapLocation >= 0) f->glUniform1f(nSwapLocation, 1.0f);
		f->glBindVertexArray(nVAO);
		QtGLUpdateQuad(f);
		const bool bBlur = (nDrawTexture == nTexture) && QtGLMotionBlurBegin(f, nDrawFilter);
		f->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
		if (bBlur) f->glDisable(GL_BLEND);
		f->glBindVertexArray(0);

		QtGLOsdDraw(f, Dest, nWinHeight, fDpr);
		if (QtGLStatusBits() && QtGLOsdProgram(f)) {
			QtGLStatusDraw(f, Dest, nWinHeight, (fDpr > 1.0) ? fDpr : 1.0);
		}
		if ((nTinyMsgTimer || nJoyMsgTimer) && QtGLOsdProgram(f)) {
			const qreal fScale = (fDpr > 1.0) ? fDpr : 1.0;
			QtGLOsdTinyDraw(f, Dest, nWinHeight, fScale);
			QtGLOsdJoyDraw(f, Dest, nWinHeight, fScale);
		}
	}

	ScrnGetGLContext()->swapBuffers(pWindow);

	return 0;
}

static INT32 QtGLScale(RECT* pRect, INT32 nWidth, INT32 nHeight)
{
	return VidSScaleImage(pRect, nWidth, nHeight, bVidScanRotate);
}

static INT32 QtGLGetSettings(InterfaceInfo* pInfo)
{
	if (bQtGLReady && ScrnGetGLContext()) {
		TCHAR szString[MAX_PATH] = _T("");
		_sntprintf(szString, MAX_PATH, _T("Image %ix%i, rotation %i"), nGameImageWidth, nGameImageHeight, nRotateGame);
		IntInfoAddStringModule(pInfo, szString);
		if (nPreScaleEffect) {
			_sntprintf(szString, MAX_PATH, _T("Prescaling using %s (%ix zoom)"), VidSoftFXGetEffect(nPreScaleEffect), nPreScaleZoom);
			IntInfoAddStringModule(pInfo, szString);
		}
	}
	return 0;
}

INT32 VidSNewShortMsg(const TCHAR* pText, INT32 nRGB, INT32 nDuration, INT32 nPriority)
{
	if (nShortMsgTimer && nShortMsgPriority > nPriority) {
		return 1;
	}

	INT32 nSize = _tcslen(pText);
	if (nSize > 31) {
		nSize = 31;
	}
	memcpy(szShortMsg, pText, nSize * sizeof(TCHAR));
	szShortMsg[nSize] = 0;

	nShortMsgRGB = nRGB ? (UINT32)nRGB : 0xFFFF7F;
	nShortMsgTimer = nFramesEmulated + (nDuration ? nDuration : 120);
	nShortMsgPriority = nPriority;
	bShortMsgDirty = true;

	return 0;
}

void VidSKillShortMsg()
{
	nShortMsgTimer = 0;
}

INT32 VidSNewTinyMsg(const TCHAR* pText, INT32 nRGB, INT32 nDuration, INT32 nPriority)
{
	if (nTinyMsgTimer && nTinyMsgPriority > nPriority) {
		return 1;
	}

	INT32 nSize = _tcslen(pText);
	if (nSize > 63) {
		nSize = 63;
	}
	memcpy(szTinyMsg, pText, nSize * sizeof(TCHAR));
	szTinyMsg[nSize] = 0;

	nTinyMsgRGB = nRGB ? (UINT32)nRGB : 0xFFFF7F;
	nTinyMsgTimer = nFramesEmulated + (nDuration ? nDuration : 120);
	nTinyMsgPriority = nPriority;
	bTinyMsgDirty = true;

	return 0;
}

void VidSKillTinyMsg()
{
	nTinyMsgTimer = 0;
}

INT32 VidSNewJoystickMsg(const TCHAR* pText, INT32 nRGB, INT32 nDuration, INT32 nLineNo)
{
	if (!pText) {
		memset(szJoyMsg, 0, sizeof(szJoyMsg));
		bJoyMsgDirty = true;
		return 0;
	}

	nJoyMsgPlayers = nLineNo & 0x30;
	const INT32 nLayer = (nLineNo & 4) ? 0 : 1;
	const INT32 nLine = nLineNo & 3;
	if (nLine > 2) {
		return 1;
	}

	INT32 nSize = _tcslen(pText);
	if (nSize > 63) {
		nSize = 63;
	}
	memcpy(szJoyMsg[nLayer][nLine], pText, nSize * sizeof(TCHAR));
	szJoyMsg[nLayer][nLine][nSize] = 0;

	nJoyMsgRGB[nLayer] = nRGB ? (UINT32)nRGB : 0xFFFF7F;
	nJoyMsgTimer = nFramesEmulated + (nDuration ? nDuration : 120);
	bJoyMsgDirty = true;

	return 0;
}

struct VidOut VidOutQtGL = { QtGLInit, QtGLExit, QtGLFrame, QtGLPaint, QtGLScale, QtGLGetSettings, _T("Qt6 OpenGL video output") };


static void QtGLLibraAddMRU(const TCHAR* szPath)
{
	INT32 nFound = LIBRA_PRESET_MRU_SIZE - 1;
	for (INT32 i = 0; i < LIBRA_PRESET_MRU_SIZE; i++) {
		if (_tcscmp(szVidLibrashaderPresetMRU[i], szPath) == 0) {
			nFound = i;
			break;
		}
	}
	for (INT32 i = nFound; i > 0; i--) {
		_tcscpy(szVidLibrashaderPresetMRU[i], szVidLibrashaderPresetMRU[i - 1]);
	}
	_tcsncpy(szVidLibrashaderPresetMRU[0], szPath, MAX_PATH - 1);
	szVidLibrashaderPresetMRU[0][MAX_PATH - 1] = 0;
}

bool VidQtSetShader(const TCHAR* szPath)
{
	_tcsncpy(szVidLibrashaderPreset, szPath ? szPath : _T(""), MAX_PATH - 1);
	szVidLibrashaderPreset[MAX_PATH - 1] = 0;
	if (szVidLibrashaderPreset[0]) {
		QtGLLibraAddMRU(szVidLibrashaderPreset);
	}

	bool bOk = true;
	if (bQtGLReady && ScrnMakeCurrent()) {
		QtGLLibraFree();
		QtGLLibraInit();
		if (szVidLibrashaderPreset[0] && pLibraChain == NULL) {
			szVidLibrashaderPreset[0] = 0;
			bOk = false;
		}
		QtGLPaint(0);
		ScrnSettleRepaint();
	}
	return bOk;
}

bool VidQtShaderLoaded()
{
	return pLibraChain != NULL;
}

INT32 VidQtShaderParamCount()
{
	return pLibraChain ? (INT32)LibraParams.size() : 0;
}

bool VidQtShaderGetParam(INT32 n, const char** pszName, const char** pszDesc, float* pValue, float* pMin, float* pMax, float* pStep, float* pDefault)
{
	if (n < 0 || n >= VidQtShaderParamCount()) {
		return false;
	}
	const LibraParam& r = LibraParams[n];
	*pszName = r.szName.constData();
	*pszDesc = r.szDesc.isEmpty() ? r.szName.constData() : r.szDesc.constData();
	*pValue = r.fValue;
	*pMin = r.fMin;
	*pMax = r.fMax;
	*pStep = r.fStep;
	*pDefault = r.fDefault;
	return true;
}

void VidQtShaderSetParam(INT32 n, float fValue)
{
	if (n < 0 || n >= VidQtShaderParamCount()) {
		return;
	}
	LibraParams[n].fValue = fValue;
	Libra.gl_filter_chain_set_param(&pLibraChain, LibraParams[n].szName.constData(), fValue);
}

INT32 VidQtShaderSaveParams()
{
	if (pLibraChain == NULL || LibraParams.empty()) {
		return 1;
	}
	QDir().mkpath(QStringLiteral("config/shaders"));
	FILE* fp = fopen(QtGLLibraParamFile().constData(), "wt");
	if (fp == NULL) {
		return 1;
	}
	fprintf(fp, "# Parameters for %s\n", szVidLibrashaderPreset);
	for (const LibraParam& r : LibraParams) {
		fprintf(fp, "%s = %s\n", r.szName.constData(), QByteArray::number(r.fValue, 'f', 6).constData());
	}
	fclose(fp);
	return 0;
}

bool VidQtPicture(RECT* pRect, INT32* pnGameWidth, INT32* pnGameHeight)
{
	if (LastDest.right <= LastDest.left || LastDest.bottom <= LastDest.top || nGameWidth <= 0 || nGameHeight <= 0) {
		return false;
	}
	*pRect = LastDest;
	*pnGameWidth = nGameWidth;
	*pnGameHeight = nGameHeight;
	return true;
}

void VidQtShaderRemember(const TCHAR* szPath)
{
	_tcsncpy(szVidLibrashaderPreset, szPath ? szPath : _T(""), MAX_PATH - 1);
	szVidLibrashaderPreset[MAX_PATH - 1] = 0;
	if (szVidLibrashaderPreset[0]) {
		QtGLLibraAddMRU(szVidLibrashaderPreset);
	}
}

bool VidQtGLBelow33()
{
	QOpenGLContext* pContext = ScrnGetGLContext();
	if (pContext == NULL) {
		return false;
	}
	return !pContext->isOpenGLES() && pContext->format().version() < qMakePair(3, 3);
}
