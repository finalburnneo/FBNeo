/* -----------------------------------------------------------------------
 * GGPO.net (http://ggpo.net)  -  Copyright 2009 GroundStorm Studios, LLC.
 *
 * Use of this software is governed by the MIT license that can be found
 * in the LICENSE file.
 *
 * FBNeo: completed for POSIX builds (upstream header only declared
 * GetCurrentTimeMS). Socket/error compatibility mappings let the
 * platform-neutral GGPO sources build without Winsock.
 */

#ifndef _GGPO_LINUX_H_
#define _GGPO_LINUX_H_

#include <stdio.h>
#include <stdarg.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>

typedef int SOCKET;
typedef unsigned int DWORD;
typedef int HANDLE;

#define INVALID_SOCKET   (-1)
#define SOCKET_ERROR     (-1)
#define WSAEWOULDBLOCK   EAGAIN
#define WSAGetLastError() errno
#define closesocket(s)   close(s)

#ifndef MAX_PATH
#define MAX_PATH 512
#endif

#ifndef FALSE
#define FALSE 0
#endif
#ifndef TRUE
#define TRUE 1
#endif

class Platform {
public:  // types
   typedef pid_t ProcessID;

public:  // functions
   static ProcessID GetProcessID() { return getpid(); }
   static void AssertFailed(char *msg) { (void)msg; }
   static unsigned int GetCurrentTimeMS();
   static int GetConfigInt(const char* name);
   static bool GetConfigBool(const char* name);
};

#endif
