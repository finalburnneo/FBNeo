#pragma once

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdarg.h>
#include <time.h>
#include <wchar.h>

typedef char TCHAR;

#ifndef _T
#define _T(x)           x
#endif
#define _TEXT(x)        x

#define _tcslen         strlen
#define _tcscpy         strcpy
#define _tcsncpy        strncpy
#define _tcscat         strcat
#define _tcsncat        strncat
#define _tcscmp         strcmp
#define _tcsncmp        strncmp
#define _tcsicmp        strcasecmp
#define _tcsnicmp       strncasecmp
#define _stricmp        strcasecmp
#define _strnicmp       strncasecmp
#define _tcschr         strchr
#define _tcsrchr        strrchr
#define _tcsstr         strstr
#define _tcstok         strtok
#define _tcspbrk        strpbrk
#define _tcsspn         strspn
#define _tcscspn        strcspn
#define _tcsdup         strdup
#define _tcstol         strtol
#define _tcstoll        strtoll
#define _tcstoul        strtoul
#define _tcstod         strtod
#define _ttoi           atoi
#define _tstoi          atoi
#define _ttol           atol
#define _totlower       tolower
#define _totupper       toupper
#define _tasctime       asctime

#define _istspace       isspace
#define _istdigit       isdigit
#define _istalpha       isalpha
#define _istalnum       isalnum
#define _istupper       isupper
#define _istlower       islower
#define _istprint       isprint

#define _stprintf       sprintf
#define _sntprintf      snprintf
#define _vstprintf      vsprintf
#define _vsntprintf     vsnprintf
#define _ftprintf       fprintf
#define _vftprintf      vfprintf
#define _tprintf        printf
#define _stscanf        sscanf
#define _ftscanf        fscanf

#ifdef __cplusplus
extern "C"
#endif
FILE* QtTextFopen(const char* pszFileName, const char* pszMode);
#define _tfopen         QtTextFopen
#define _fgetts         fgets
#define _fputts         fputs
#define _tremove        remove
#define _trename        rename
#define _tunlink        unlink
#define _tgetenv        getenv
