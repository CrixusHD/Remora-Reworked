#ifndef VERSION_H
#define VERSION_H

// The only place for the version name. Never reuse a name (see docs/howto/bauen.md).
#define REMORA_VERSION "reworked-v11"

// version_build.h is written by tools/build_firmware.py into its build copy only, never into the repository.
#if __has_include("version_build.h")
#include "version_build.h"
#else
#define REMORA_GIT_HASH "IDE-Build, Hash unbekannt"
#endif

#endif
