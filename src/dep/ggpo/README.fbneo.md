Vendored GGPO SDK for FBNeo
============================

Source: https://github.com/pond3r/ggpo at commit
7ddadef8546a7d99ff0b3530c6056bc8ee4b9c0a (master).
License: MIT, see LICENSE in this directory (Copyright (c) 2009-2019
GroundStorm Studios, LLC). The old non-commercial GGPO licence that
kept this out of FBNeo no longer applies to this release.

Layout mirrors upstream src/: include/ggponet.h is the public API,
lib/ggpo/ is the library (p2p, spectator and synctest backends,
UDP transport). Upstream's bundled zlib.h/zconf.h were not copied:
GGPO sources do not include them and FBNeo ships its own zlib.

FBNeo-local patches (search for "FBNeo:" in the sources):
- main.cpp: DllMain guarded with _WIN32 so non-Windows static builds work.
  Renamed to ggpo_main.cpp locally (FBNeo frontends have their own main.cpp,
  and the makefile object rules are basename-based).
- platform_linux.h/.cpp: completed the POSIX platform layer
  (sockets, errno-based WSAGetLastError, env-based config,
  clock_gettime timer). Upstream's platform_linux.cpp did not compile.
- poll.h/.cpp: POSIX Pump() sleeps and fires loop/periodic sinks;
  GGPO registers no OS handles (UDP uses loop sinks).
- types.h: MSVC-only pragma guarded; <climits> for INT_MAX;
  _WIN32 (not _WINDOWS) selects the Windows platform header.
- ggponet.h: __cdecl defined away on non-Windows compilers.
- udp.cpp: fcntl(O_NONBLOCK) instead of ioctlsocket; no SO_DONTLINGER
  on POSIX; socklen_t for recvfrom.
- udp_proto.h/.cpp: unqualified nested constructor name (standard C++);
  POSIX in_addr.s_addr access.
- p2p.cpp: usleep(1000) instead of Sleep(1) on POSIX.
- game_input.cpp, input_queue.cpp, log.cpp, synctest.cpp, udp*.cpp:
  sprintf_s/strcpy_s/strncat_s/fopen_s/vsprintf_s replaced with the
  portable snprintf/strcpy/strncat/fopen/vsnprintf forms; synctest
  log paths use forward slashes (also valid on Windows); synctest
  debug-break/output guarded for Windows.

To update: re-copy upstream src/include and src/lib/ggpo, re-apply
the patches above, drop zlib.h/zconf.h again.
