/*
 * C++ runtime functions for the Remora firmware (no exceptions, no clean-up at exit)
 * Copyright (C) 2027 the authors of Remora-Reworked
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
 * version. See the file LICENSE.
 */

#include <cstdlib>

// new and delete use the heap of the C library directly. The versions of the C++ library would throw std::bad_alloc and
// pull in the code for exceptions. new returns nullptr when the heap is full
void* operator new(std::size_t size)			{ return std::malloc(size); }
void* operator new[](std::size_t size)			{ return std::malloc(size); }
void operator delete(void* memory)				{ std::free(memory); }
void operator delete[](void* memory)			{ std::free(memory); }

// The compiler registers the destructors of global objects here (ARM C++ ABI). main() never returns, they are never called
extern "C" int __aeabi_atexit(void*, void (*)(void*), void*)
{
	return 0;
}

// Replaces the version of the C++ library, which would pull in the code to print names of exceptions. The watchdog resets
namespace __gnu_cxx
{
void __verbose_terminate_handler()
{
	for (;;)
	{
	}
}
}
