#pragma once
#if __has_include("board_fakes.h")
#include "board_fakes.h"					// Tests mit fakes/board (ethernet.cpp, tftpserver.cpp)
#else
#include "fake_mcu.h"
#endif
#define BOARD_DebugConsoleSrcFreq() 80000000U
