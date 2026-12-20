/* -----------------------------------------------------------------------
 * GGPO.net (http://ggpo.net)  -  Copyright 2009 GroundStorm Studios, LLC.
 *
 * Use of this software is governed by the MIT license that can be found
 * in the LICENSE file.
 *
 * FBNeo: upstream file did not compile (missing semicolons/return).
 * Rewritten to implement the same Platform interface as
 * platform_windows.cpp, reading settings from the environment.
 */

#include "types.h"
#include "platform_linux.h"
#include <time.h>
#include <strings.h>

unsigned int Platform::GetCurrentTimeMS()
{
   static struct timespec start;
   static bool start_set = false;
   struct timespec current;

   clock_gettime(CLOCK_MONOTONIC, &current);
   if (!start_set) {
      start = current;
      start_set = true;
      return 0;
   }
   return (unsigned int)(((current.tv_sec - start.tv_sec) * 1000) +
                         ((current.tv_nsec - start.tv_nsec) / 1000000));
}

int Platform::GetConfigInt(const char* name)
{
   const char *value = getenv(name);
   if (!value) {
      return 0;
   }
   return atoi(value);
}

bool Platform::GetConfigBool(const char* name)
{
   const char *value = getenv(name);
   if (!value) {
      return false;
   }
   return atoi(value) != 0 || strcasecmp(value, "true") == 0;
}
