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

#include "Archive.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>
#include <strings.h>

// The MINIZ_* options come from CMakeLists.txt (the same for miniz.c): no
// stdio (the zip is read through ReadFile below), no time, no writing, and
// no CRC checks of its own (ReadAll checks, timed).
#include "third_party/miniz/miniz.h"

#ifdef __SWITCH__
#include <switch/arm/counter.h>
#else
#include <chrono>
#endif
#ifdef __ARM_FEATURE_CRC32
#include <arm_acle.h>
#endif

namespace Switch2
{
namespace Archive
{

namespace
{

// Compressed data is read in pieces of this size (miniz's read buffer), and
// a stored member in pieces of kStoredChunk, so that progress moves.
constexpr size_t kReadBuffer = 1 << 20;
constexpr size_t kStoredChunk = 4 << 20;

bool EndsWith(const std::string& s, const char* ext)
{
    const size_t n = strlen(ext);
    return s.size() >= n && !strcasecmp(s.c_str() + s.size() - n, ext);
}

u16 ReadLE16(const u8* p)
{
    return (u16)(p[0] | (p[1] << 8));
}

u32 ReadLE32(const u8* p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

// zlib's CRC-32 (the zip's), continuing from crc (0 to start). With the
// CPU's CRC32 instructions (ARMv8.1 and later, so the Switch 2's), 8 bytes
// each; miniz's table goes a byte at a time (157 MB/s at 1100 MHz: half of
// a big ROM's unzip time, before this).
u32 Crc32(u32 crc, const u8* p, size_t n)
{
#ifdef __ARM_FEATURE_CRC32
    u32 c = ~crc;
    for (; n >= 8; p += 8, n -= 8)
    {
        u64 v;
        memcpy(&v, p, 8); // little-endian: the first byte goes in first
        c = __crc32d(c, v);
    }
    for (; n > 0; p++, n--)
        c = __crc32b(c, *p);
    return ~c;
#else
    return (u32)mz_crc32(crc, p, n);
#endif
}

u64 NowUS()
{
#ifdef __SWITCH__
    return armTicksToNs(armGetSystemTick()) / 1000;
#else
    return (u64)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
#endif
}

}

bool IsZipName(const std::string& name)
{
    return EndsWith(name, ".zip");
}

bool IsRomName(const std::string& name)
{
    return EndsWith(name, ".nds") || EndsWith(name, ".dsi") || EndsWith(name, ".srl") || EndsWith(name, ".ids");
}

bool IsGbaName(const std::string& name)
{
    return EndsWith(name, ".gba") || EndsWith(name, ".agb");
}

bool IsMember(const std::string& path)
{
    return path.find(kSeparator) != std::string::npos;
}

bool Split(const std::string& path, std::string& zip, std::string& inner)
{
    const size_t bar = path.find(kSeparator);
    if (bar == std::string::npos)
    {
        zip.clear();
        inner.clear();
        return false;
    }
    zip = path.substr(0, bar);
    inner = path.substr(bar + 1);
    return true;
}

std::string Join(const std::string& zip, const std::string& inner)
{
    return zip + kSeparator + inner;
}

const char* ErrorName(Error error)
{
    switch (error)
    {
    case Error::None: return "no error";
    case Error::CannotOpen: return "cannot open";
    case Error::NotZip: return "not a zip";
    case Error::NoMember: return "no such file";
    case Error::Unsupported: return "unsupported compression or encryption";
    case Error::TooLarge: return "too large";
    case Error::NoMemory: return "out of memory";
    case Error::Damaged: return "damaged";
    }
    return "?";
}

struct Zip::State
{
    mz_zip_archive Archive;
    FILE* File = nullptr;
    u64 Pos = 0;      // the file's position, to skip needless seeks
    bool Ready = false;

    // While ReadAll runs.
    const std::function<void(u64, u64)>* Progress = nullptr;
    u64 Done = 0, Total = 0;
    ReadStats* Stats = nullptr;

    void Report(u64 done)
    {
        if (!Progress || !*Progress)
            return;
        const u64 t = NowUS();
        (*Progress)(done, Total);
        if (Stats)
        {
            Stats->ProgressUS += NowUS() - t;
            Stats->ProgressCalls++;
        }
    }

    // miniz's read callback: n bytes at offset ofs of the zip.
    static size_t ReadFile(void* opaque, mz_uint64 ofs, void* buf, size_t n)
    {
        State* s = static_cast<State*>(opaque);
        u64 t = NowUS();
        if (s->Stats)
            s->Stats->Reads++;
        if (s->Pos != ofs)
        {
            if (s->Stats)
                s->Stats->Seeks++;
            if (fseeko(s->File, (off_t)ofs, SEEK_SET) != 0)
                return 0;
            s->Pos = ofs;
        }
        size_t total = 0;
        while (total < n)
        {
            const size_t chunk = std::min(n - total, kStoredChunk);
            const size_t got = fread(static_cast<u8*>(buf) + total, 1, chunk, s->File);
            total += got;
            s->Pos += got;
            if (s->Stats)
            {
                s->Stats->ReadUS += NowUS() - t;
                s->Stats->ReadBytes += got;
            }
            if (s->Progress && *s->Progress)
            {
                s->Done = std::min(s->Total, s->Done + got);
                s->Report(s->Done);
            }
            t = NowUS();
            if (got < chunk)
            {
                s->Pos = ~0ull; // an error or the end: seek again next time
                break;
            }
        }
        return total;
    }
};

Zip::Zip() = default;

Zip::~Zip()
{
    Close();
}

bool Zip::IsOpen() const
{
    return S && S->Ready;
}

bool Zip::Open(const std::string& path)
{
    Close();
    ZipPath = path;
    S = std::make_unique<State>();
    S->File = fopen(path.c_str(), "rb");
    if (!S->File)
    {
        Last = Error::CannotOpen;
        S.reset();
        return false;
    }
    u64 size = 0;
    if (fseeko(S->File, 0, SEEK_END) == 0)
    {
        const off_t end = ftello(S->File);
        size = end > 0 ? (u64)end : 0;
    }
    S->Pos = ~0ull; // unknown: the first read seeks

    mz_zip_zero_struct(&S->Archive);
    S->Archive.m_pRead = State::ReadFile;
    S->Archive.m_pIO_opaque = S.get();
    if (size == 0 || !mz_zip_reader_init(&S->Archive, size, 0))
    {
        const mz_zip_error e = size ? mz_zip_get_last_error(&S->Archive) : MZ_ZIP_FILE_READ_FAILED;
        Last = (e == MZ_ZIP_FILE_READ_FAILED || e == MZ_ZIP_FILE_SEEK_FAILED) ? Error::CannotOpen : Error::NotZip;
        fclose(S->File);
        S.reset();
        return false;
    }
    S->Ready = true;
    Last = Error::None;
    return true;
}

void Zip::Close()
{
    if (!S)
        return;
    if (S->Ready)
        mz_zip_reader_end(&S->Archive);
    if (S->File)
        fclose(S->File);
    S.reset();
}

std::vector<Member> Zip::Members(bool (*accept)(const std::string& name))
{
    std::vector<Member> out;
    if (!IsOpen())
    {
        Last = Error::NotZip;
        return out;
    }
    const mz_uint count = mz_zip_reader_get_num_files(&S->Archive);
    for (mz_uint i = 0; i < count; i++)
    {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&S->Archive, i, &st) || st.m_is_directory)
            continue;
        char name[MZ_ZIP_MAX_ARCHIVE_FILENAME_SIZE];
        if (!mz_zip_reader_get_filename(&S->Archive, i, name, sizeof(name)))
            continue;
        if (!accept(name))
            continue;
        Member m;
        m.Name = name;
        m.Size = st.m_uncomp_size;
        m.Packed = st.m_comp_size;
        m.Method = st.m_method;
        out.push_back(std::move(m));
    }
    Last = Error::None;
    return out;
}

bool Zip::Locate(const std::string& inner, u32& index)
{
    if (!IsOpen())
    {
        Last = Error::NotZip;
        return false;
    }
    const int i = mz_zip_reader_locate_file(&S->Archive, inner.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (i < 0)
    {
        Last = Error::NoMember;
        return false;
    }
    index = (u32)i;
    return true;
}

bool Zip::Find(const std::string& inner, Member& out)
{
    u32 index = 0;
    mz_zip_archive_file_stat st;
    if (!Locate(inner, index) || !mz_zip_reader_file_stat(&S->Archive, index, &st))
        return false;
    out.Name = inner;
    out.Size = st.m_uncomp_size;
    out.Packed = st.m_comp_size;
    out.Method = st.m_method;
    Last = Error::None;
    return true;
}

// Where a stored member's data starts: after its local header, whose name
// and extra field may differ in length from the central directory's.
bool Zip::DataOffset(u32 index, u64& offset)
{
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&S->Archive, index, &st))
        return false;
    u8 header[30];
    if (State::ReadFile(S.get(), st.m_local_header_ofs, header, sizeof(header)) != sizeof(header) ||
        ReadLE32(header) != 0x04034B50)
        return false;
    offset = st.m_local_header_ofs + sizeof(header) + ReadLE16(header + 26) + ReadLE16(header + 28);
    return true;
}

size_t Zip::ReadAt(const std::string& inner, u64 offset, void* out, size_t len)
{
    u32 index = 0;
    mz_zip_archive_file_stat st;
    if (!Locate(inner, index) || !mz_zip_reader_file_stat(&S->Archive, index, &st))
        return 0;
    if (!st.m_is_supported || st.m_is_encrypted)
    {
        Last = Error::Unsupported;
        return 0;
    }
    Last = Error::None;
    if (offset >= st.m_uncomp_size)
        return 0;
    len = (size_t)std::min<u64>(len, st.m_uncomp_size - offset);

    if (st.m_method == 0)
    {
        u64 data = 0;
        if (!DataOffset(index, data))
        {
            Last = Error::Damaged;
            return 0;
        }
        return State::ReadFile(S.get(), data + offset, out, len);
    }

    mz_zip_reader_extract_iter_state* it = mz_zip_reader_extract_iter_new(&S->Archive, index, 0);
    if (!it)
    {
        Last = Error::Damaged;
        return 0;
    }
    // Inflate up to offset into a scratch buffer, then into out.
    u8 skip[16384];
    u64 left = offset;
    while (left > 0)
    {
        const size_t want = (size_t)std::min<u64>(left, sizeof(skip));
        const size_t got = mz_zip_reader_extract_iter_read(it, skip, want);
        if (got != want)
        {
            mz_zip_reader_extract_iter_free(it);
            Last = Error::Damaged;
            return 0;
        }
        left -= got;
    }
    const size_t got = mz_zip_reader_extract_iter_read(it, out, len);
    mz_zip_reader_extract_iter_free(it);
    if (got != len)
        Last = Error::Damaged;
    return got;
}

bool Zip::ReadAll(const std::string& inner, std::unique_ptr<u8[]>& data, u64& length, u64 maxSize,
                  const std::function<void(u64, u64)>& progress)
{
    u32 index = 0;
    mz_zip_archive_file_stat st;
    if (!Locate(inner, index) || !mz_zip_reader_file_stat(&S->Archive, index, &st))
        return false;
    if (!st.m_is_supported || st.m_is_encrypted)
    {
        Last = Error::Unsupported;
        return false;
    }
    if (st.m_uncomp_size == 0 || st.m_uncomp_size > maxSize)
    {
        Last = Error::TooLarge;
        return false;
    }

    Stats = ReadStats();
    const u64 start = NowUS();
    std::unique_ptr<u8[]> out(new (std::nothrow) u8[st.m_uncomp_size]);
    std::unique_ptr<u8[]> readBuffer(st.m_method ? new (std::nothrow) u8[kReadBuffer] : nullptr);
    Stats.AllocUS = NowUS() - start;
    if (!out || (st.m_method && !readBuffer))
    {
        Last = Error::NoMemory;
        return false;
    }

    S->Progress = &progress;
    S->Stats = &Stats;
    S->Done = 0;
    S->Total = st.m_comp_size;
    S->Report(0);
    const u64 extractStart = NowUS();
    const bool ok = mz_zip_reader_extract_to_mem_no_alloc(&S->Archive, index, out.get(), (size_t)st.m_uncomp_size, 0,
                                                          readBuffer.get(), readBuffer ? kReadBuffer : 0);
    const u64 extractUS = NowUS() - extractStart;
    S->Progress = nullptr;
    S->Stats = nullptr;
    Stats.InflateUS = extractUS - std::min(extractUS, Stats.ReadUS + Stats.ProgressUS);
    Stats.TotalUS = NowUS() - start;
    if (!ok)
    {
        switch (mz_zip_get_last_error(&S->Archive))
        {
        case MZ_ZIP_FILE_READ_FAILED:
        case MZ_ZIP_FILE_SEEK_FAILED: Last = Error::CannotOpen; break;
        case MZ_ZIP_UNSUPPORTED_METHOD:
        case MZ_ZIP_UNSUPPORTED_ENCRYPTION: Last = Error::Unsupported; break;
        case MZ_ZIP_ALLOC_FAILED: Last = Error::NoMemory; break;
        default: Last = Error::Damaged; break;
        }
        return false;
    }

    // miniz's own check is off (CMakeLists.txt): the same check, timed.
    const u64 crcStart = NowUS();
    const u32 crc = Crc32(0, out.get(), (size_t)st.m_uncomp_size);
    Stats.CrcUS = NowUS() - crcStart;
    Stats.TotalUS = NowUS() - start;
    if (crc != st.m_crc32)
    {
        Last = Error::Damaged;
        return false;
    }
    data = std::move(out);
    length = st.m_uncomp_size;
    Last = Error::None;
    return true;
}

}
}
