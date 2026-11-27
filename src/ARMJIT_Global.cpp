#include "ARMJIT_Global.h"
#include "ARMJIT_Memory.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__SWITCH2__)
#include <switch.h>
#include <kaihen.h>
#include "Platform.h"
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <stdio.h>
#include <stdint.h>

#include <algorithm>
#include <mutex>

namespace melonDS
{

namespace ARMJIT_Global
{

std::mutex globalMutex;

#if defined(__SWITCH2__)

using Platform::Log;
using Platform::LogLevel;

static Jit CodeJit;
static bool CodeJitCreated = false;
static bool CodeMemInUse = false;
static CodeMemStats Stats;

void* AllocateCodeMem()
{
    std::lock_guard guard(globalMutex);

    if (CodeMemInUse)
    {
        Log(LogLevel::Error, "JIT: the code memory is already in use\n");
        return nullptr;
    }

    if (!CodeJitCreated)
    {
        Result rc = jitCreate(&CodeJit, CodeMemorySliceSize);
        if (R_FAILED(rc))
        {
            Log(LogLevel::Error, "JIT: jitCreate (%zu MiB) failed: 0x%x\n", CodeMemorySliceSize >> 20, rc);
            return nullptr;
        }
        CodeJitCreated = true;
        Log(LogLevel::Info, "JIT: code memory %zu MiB, staging %p, executable %p, type %d\n",
            CodeMemorySliceSize >> 20, jitGetRwAddr(&CodeJit), jitGetRxAddr(&CodeJit), (int)CodeJit.type);
    }

    CodeMemInUse = true;
    return jitGetRwAddr(&CodeJit);
}

void FreeCodeMem(void* codeMem)
{
    // Kept for the next console (see ARMJIT_Global.h).
    std::lock_guard guard(globalMutex);
    CodeMemInUse = false;
}

u8* CodeMemRX(const void* rw)
{
    return static_cast<u8*>(jitGetRxAddr(&CodeJit))
        + (static_cast<const u8*>(rw) - static_cast<const u8*>(jitGetRwAddr(&CodeJit)));
}

// One request carries at most this many bytes and ranges: 64 KiB is the
// largest single publish measured on hardware (SW2PS2's probe). Blocks are far
// smaller; only the shared thunks at startup are split.
static constexpr size_t MaxPublishBytes = 64 * 1024;
static constexpr size_t MaxPublishRanges = 4;

static bool SendPublish(const KaihenJitRange* request, size_t n, u64 bytes)
{
    const u64 start = armGetSystemTick();
    Result rc = kaihenJitPublishRanges(&CodeJit, request, n);
    const u64 ticks = armGetSystemTick() - start;

    Stats.Requests++;
    Stats.Bytes += bytes;
    Stats.Ticks += ticks;
    if (ticks > Stats.MaxTicks)
        Stats.MaxTicks = ticks;
    if (R_FAILED(rc))
    {
        if (Stats.Failures++ == 0)
            Log(LogLevel::Error, "JIT: publishing %zu ranges (%llu bytes) failed: 0x%x\n",
                n, (unsigned long long)bytes, rc);
        return false;
    }
    return true;
}

bool PublishCode(const CodeRange* ranges, size_t count)
{
    KaihenJitRange request[MaxPublishRanges];
    size_t n = 0;
    u64 bytes = 0;
    bool ok = true;
    const u8* base = static_cast<const u8*>(jitGetRwAddr(&CodeJit));

    for (size_t i = 0; i < count; i++)
    {
        u64 offset = static_cast<const u8*>(ranges[i].Start) - base;
        u64 left = ranges[i].Size;
        while (left > 0)
        {
            if (n == MaxPublishRanges || bytes == MaxPublishBytes)
            {
                ok &= SendPublish(request, n, bytes);
                n = 0;
                bytes = 0;
            }
            const u64 piece = std::min<u64>(left, MaxPublishBytes - bytes);
            request[n].offset = offset;
            request[n].size = piece;
            n++;
            bytes += piece;
            offset += piece;
            left -= piece;
        }
    }
    if (n > 0)
        ok &= SendPublish(request, n, bytes);
    return ok;
}

CodeMemStats TakeCodeMemStats()
{
    CodeMemStats stats = Stats;
    Stats = CodeMemStats();
    return stats;
}

void ShutdownCodeMem()
{
    std::lock_guard guard(globalMutex);
    if (CodeJitCreated && !CodeMemInUse)
    {
        jitClose(&CodeJit);
        CodeJitCreated = false;
    }
}

int RefCounter = 0;

// No fault handler (kaiHEN delivers no memory faults) and no static code
// memory to unprotect.
void Init()
{
    std::lock_guard guard(globalMutex);
    RefCounter++;
}

void DeInit()
{
    std::lock_guard guard(globalMutex);
    RefCounter--;
}

#else

#if !defined(__APPLE__) && !defined(__NetBSD__) && !defined(__OpenBSD__)
static constexpr size_t NumCodeMemSlices = 4;
static constexpr size_t CodeMemoryAlignedSize = NumCodeMemSlices * CodeMemorySliceSize;

// I haven't heard of pages larger than 16 KB
u8 CodeMemory[CodeMemoryAlignedSize + 16*1024];

u32 AvailableCodeMemSlices = (1 << NumCodeMemSlices) - 1;

u8* GetAlignedCodeMemoryStart()
{
    return reinterpret_cast<u8*>((reinterpret_cast<intptr_t>(CodeMemory) + (16*1024-1)) & ~static_cast<intptr_t>(16*1024-1));
}
#endif

int RefCounter = 0;

void* AllocateCodeMem()
{
    std::lock_guard guard(globalMutex);

#if !defined(__APPLE__) && !defined(__NetBSD__) && !defined(__OpenBSD__)
    if (AvailableCodeMemSlices)
    {
        int slice = __builtin_ctz(AvailableCodeMemSlices);
        AvailableCodeMemSlices &= ~(1 << slice);
        //printf("allocating slice %d\n", slice);
        return &GetAlignedCodeMemoryStart()[slice * CodeMemorySliceSize];
    }
#endif

    // allocate
#ifdef _WIN32
    return VirtualAlloc(nullptr, CodeMemorySliceSize, MEM_RESERVE|MEM_COMMIT, PAGE_EXECUTE_READWRITE);
#elif defined(__APPLE__) && defined(__aarch64__)
    return mmap(NULL, CodeMemorySliceSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS | MAP_JIT,-1, 0);
#elif defined(__NetBSD__)
    return mmap(nullptr, CodeMemorySliceSize, PROT_MPROTECT(PROT_READ | PROT_WRITE | PROT_EXEC), MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#else
    //printf("mmaping...\n");
    return mmap(nullptr, CodeMemorySliceSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
}

void FreeCodeMem(void* codeMem)
{
    std::lock_guard guard(globalMutex);

#if !defined(__APPLE__) && !defined(__NetBSD__) && !defined(__OpenBSD__)
    for (int i = 0; i < NumCodeMemSlices; i++)
    {
        if (codeMem == &GetAlignedCodeMemoryStart()[CodeMemorySliceSize * i])
        {
            //printf("freeing slice\n");
            AvailableCodeMemSlices |= 1 << i;
            return;
        }
    }
#endif

#ifdef _WIN32
    VirtualFree(codeMem, CodeMemorySliceSize, MEM_RELEASE|MEM_DECOMMIT);
#else
    munmap(codeMem, CodeMemorySliceSize);
#endif
}

void Init()
{
    std::lock_guard guard(globalMutex);

    RefCounter++;
    if (RefCounter == 1)
    {
        #ifdef _WIN32
            DWORD dummy;
            VirtualProtect(GetAlignedCodeMemoryStart(), CodeMemoryAlignedSize, PAGE_EXECUTE_READWRITE, &dummy);
        #elif defined(__APPLE__) || defined(__NetBSD__) || defined(__OpenBSD__)
            // these platforms always use dynamic allocation
        #else
            mprotect(GetAlignedCodeMemoryStart(), CodeMemoryAlignedSize, PROT_EXEC | PROT_READ | PROT_WRITE);
        #endif

        ARMJIT_Memory::RegisterFaultHandler();
    }
}

void DeInit()
{
    std::lock_guard guard(globalMutex);

    RefCounter--;
    if (RefCounter == 0)
    {
        ARMJIT_Memory::UnregisterFaultHandler();
    }
}

#endif

}

}
