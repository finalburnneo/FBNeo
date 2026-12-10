#include <QCoreApplication>
#include <QProcess>
#include <QDir>
#include <QFileInfo>

#include "burner.h"
#include "scrn_qt.h"

#include <dlfcn.h>
#include <unistd.h>
#include <stdio.h>


typedef void* EGLDisplay;
typedef void* EGLContext;
typedef void* EGLConfig;
typedef void* EGLSurface;
typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
#define EGL_PLATFORM_SURFACELESS_MESA	0x31DD
#define EGL_OPENGL_API					0x30A2
#define EGL_NONE						0x3038
#define GL_VERSION_ENUM					0x1F02
#define GL_RENDERER_ENUM				0x1F01

int QtGLProbeMain()
{
	void* hEGL = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
	if (hEGL == NULL) {
		return 1;
	}
	typedef void* (*PFNGETPROC)(const char*);
	typedef EGLDisplay (*PFNGETPLATFORMDISPLAY)(EGLenum, void*, const EGLint*);
	typedef EGLBoolean (*PFNINIT)(EGLDisplay, EGLint*, EGLint*);
	typedef EGLBoolean (*PFNBINDAPI)(EGLenum);
	typedef EGLContext (*PFNCREATECONTEXT)(EGLDisplay, EGLConfig, EGLContext, const EGLint*);
	typedef EGLBoolean (*PFNMAKECURRENT)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
	typedef const unsigned char* (*PFNGLGETSTRING)(unsigned int);

	PFNGETPROC eglGetProcAddress = (PFNGETPROC)dlsym(hEGL, "eglGetProcAddress");
	if (eglGetProcAddress == NULL) return 1;
	PFNGETPLATFORMDISPLAY eglGetPlatformDisplay = (PFNGETPLATFORMDISPLAY)eglGetProcAddress("eglGetPlatformDisplayEXT");
	PFNINIT eglInitialize = (PFNINIT)dlsym(hEGL, "eglInitialize");
	PFNBINDAPI eglBindAPI = (PFNBINDAPI)dlsym(hEGL, "eglBindAPI");
	PFNCREATECONTEXT eglCreateContext = (PFNCREATECONTEXT)dlsym(hEGL, "eglCreateContext");
	PFNMAKECURRENT eglMakeCurrent = (PFNMAKECURRENT)dlsym(hEGL, "eglMakeCurrent");
	if (!eglGetPlatformDisplay || !eglInitialize || !eglBindAPI || !eglCreateContext || !eglMakeCurrent) return 1;

	EGLDisplay Dpy = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, NULL, NULL);
	EGLint nMajor = 0, nMinor = 0;
	if (Dpy == NULL || !eglInitialize(Dpy, &nMajor, &nMinor) || !eglBindAPI(EGL_OPENGL_API)) return 1;
	const EGLint Attribs[] = { EGL_NONE };
	EGLContext Ctx = eglCreateContext(Dpy, NULL, NULL, Attribs);
	if (Ctx == NULL || !eglMakeCurrent(Dpy, NULL, NULL, Ctx)) return 1;

	PFNGLGETSTRING glGetString = (PFNGLGETSTRING)eglGetProcAddress("glGetString");
	if (glGetString == NULL) return 1;
	const unsigned char* szRenderer = glGetString(GL_RENDERER_ENUM);
	const unsigned char* szVersion = glGetString(GL_VERSION_ENUM);
	printf("%s\n%s\n", szRenderer ? (const char*)szRenderer : "", szVersion ? (const char*)szVersion : "");
	fflush(stdout);
	return 0;
}


static bool bOverrideApplied = false;

static bool QtGLIsV3D()
{
	const QStringList Devices = QDir(QStringLiteral("/sys/class/drm")).entryList(QDir::Dirs | QDir::System | QDir::NoDotAndDotDot);
	for (const QString& szDev : Devices) {
		const QFileInfo Driver(QStringLiteral("/sys/class/drm/") + szDev + QStringLiteral("/device/driver"));
		if (Driver.isSymLink() && QFileInfo(Driver.symLinkTarget()).fileName() == QStringLiteral("v3d")) {
			return true;
		}
	}
	return false;
}

static bool QtGLProbe(QByteArray* pszRenderer, INT32* pnMajor, INT32* pnMinor)
{
	QProcess Probe;
	Probe.start(QCoreApplication::applicationFilePath(), { QStringLiteral("--gl-probe") });
	if (!Probe.waitForFinished(5000) || Probe.exitCode() != 0) {
		Probe.kill();
		return false;
	}
	const QList<QByteArray> Lines = Probe.readAllStandardOutput().split('\n');
	if (Lines.size() < 2) {
		return false;
	}
	*pszRenderer = Lines[0].trimmed();
	const QByteArray szVersion = Lines[1].trimmed();
	INT32 nMajor = 0, nMinor = 0;
	if (sscanf(szVersion.constData(), "%d.%d", &nMajor, &nMinor) != 2) {
		return false;
	}
	*pnMajor = nMajor;
	*pnMinor = nMinor;
	return true;
}

static void QtGLSetOverride()
{
	qputenv("MESA_GL_VERSION_OVERRIDE", "3.3");
	qputenv("MESA_GLSL_VERSION_OVERRIDE", "330");
	bOverrideApplied = true;
}

static bool QtGLUserOverride()
{
	return qEnvironmentVariableIsSet("MESA_GL_VERSION_OVERRIDE") || qEnvironmentVariableIsSet("MESA_GLSL_VERSION_OVERRIDE");
}

void QtGLOverrideCheck()
{
	const QByteArray szRestartPreset = qgetenv("FBNEO_RESTART_PRESET");
	if (!szRestartPreset.isEmpty()) {
		_tcsncpy(szVidLibrashaderPreset, szRestartPreset.constData(), MAX_PATH - 1);
		szVidLibrashaderPreset[MAX_PATH - 1] = 0;
		qunsetenv("FBNEO_RESTART_PRESET");
	}

	if (QtGLUserOverride()) {
		return;
	}
	if (szVidLibrashaderPreset[0] == 0) {
		return;
	}
	if (!QtGLIsV3D()) {
		return;
	}
	QByteArray szRenderer;
	INT32 nMajor = 0, nMinor = 0;
	if (!QtGLProbe(&szRenderer, &nMajor, &nMinor)) {
		bprintf(PRINT_ERROR, _T("*** V3D GPU found, but its OpenGL version couldn't be read - no OpenGL 3.3 override\n"));
		return;
	}
	if (nMajor > 3 || (nMajor == 3 && nMinor >= 3)) {
		return;
	}

	QtGLSetOverride();
	bprintf(PRINT_NORMAL, _T("  * Shader preset set and %s reports OpenGL %i.%i: using MESA_GL_VERSION_OVERRIDE=3.3 MESA_GLSL_VERSION_OVERRIDE=330 for FBNeo\n"), szRenderer.constData(), nMajor, nMinor);
}

bool QtGLOverrideNeedsRestart()
{
	return !bOverrideApplied && !QtGLUserOverride() && QtGLIsV3D();
}


static bool bRestartRequested = false;
static QByteArray szRestartPreset;

void QtGLOverrideRestart(const TCHAR* szPreset)
{
	szRestartPreset = QByteArray(szPreset);
	bRestartRequested = true;
	ScrnRequestQuit();
}

bool QtGLOverrideRestartRequested()
{
	return bRestartRequested;
}

void QtGLOverrideExec(char** argv)
{
	qputenv("FBNEO_RESTART_PRESET", szRestartPreset);
	const QByteArray szExe = QCoreApplication::applicationFilePath().toUtf8();
	execv(szExe.constData(), argv);
	bprintf(PRINT_ERROR, _T("*** Couldn't restart FBNeo (%s)\n"), szExe.constData());
}
