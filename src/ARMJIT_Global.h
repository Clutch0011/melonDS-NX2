/*
    Copyright 2016-2026 melonDS team

    This file is part of melonDS.

    melonDS is free software: you can redistribute it and/or modify it under
    the terms of the GNU General Public License as published by the Free
    Software Foundation, either version 3 of the License, or (at your option)
    any later version.

    melonDS is distributed in the hope that it will be useful, but WITHOUT ANY
    WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
    FOR A PARTICULAR PURPOSE. See the GNU General Public License for more details.

    You should have received a copy of the GNU General Public License along
    with melonDS. If not, see http://www.gnu.org/licenses/.
*/

#ifndef ARMJIT_GLOBAL_H
#define ARMJIT_GLOBAL_H

#include "types.h"

#include <stdlib.h>

namespace melonDS
{

namespace ARMJIT_Global
{

static constexpr size_t CodeMemorySliceSize = 1024*1024*32;

void Init();
void DeInit();

void* AllocateCodeMem();
void FreeCodeMem(void* codeMem);

#if defined(__SWITCH2__)
// Nintendo Switch 2 (kaiHEN): code memory comes from libounce's Jit API. The
// compiler writes to a staging buffer (what AllocateCodeMem returns) and
// publishes the ranges it wrote, which then become executable at the RX
// alias. The buffer is created once and kept for the life of the program
// (hbloader runs the next program in the same process, so the frontend calls
// ShutdownCodeMem before exiting).

// The executable address of a byte in the staging buffer.
u8* CodeMemRX(const void* rw);

// A range of the staging buffer to publish.
struct CodeRange
{
    const void* Start;
    size_t Size;
};

// Publishes the ranges (empty ones are skipped) in one request and makes them
// executable for the calling thread. Returns false if kaiHEN refused them.
bool PublishCode(const CodeRange* ranges, size_t count);

// What PublishCode did since the last call.
struct CodeMemStats
{
    u64 Requests = 0;
    u64 Bytes = 0;
    u64 Ticks = 0;  // system ticks spent in the requests
    u64 MaxTicks = 0;
    u32 Failures = 0;
};
CodeMemStats TakeCodeMemStats();

// Destroys the code memory. Call at exit, after the last console is gone.
void ShutdownCodeMem();
#endif

}

}

#endif