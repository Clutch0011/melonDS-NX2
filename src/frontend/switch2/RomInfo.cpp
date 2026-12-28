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

#include "RomInfo.h"

#include <algorithm>
#include <functional>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "NDS_Header.h"
#include "SPI_Firmware.h"

#include "Archive.h"
#include "Log.h"
#include "Util.h"

namespace Switch2
{

namespace
{

constexpr int kThreadPriority = 0x3B; // with the save writer: behind everything that keeps time
constexpr size_t kStackSize = 0x10000;
constexpr char kMagic[8] = {'N', 'X', '2', 'R', 'O', 'M', 'C', '3'}; // 3: moving icons

// A banner's DSi part: 8 pictures, 8 palettes and 64 steps.
constexpr size_t kAnimationSize = 8 * 512 + 8 * 32 + 64 * 2;
static_assert(offsetof(melonDS::NDSBanner, DSiIcon) + kAnimationSize == sizeof(melonDS::NDSBanner));

std::string CachePath()
{
    return DataPath("romcache.bin");
}

void AppendUTF8(std::string& out, u32 c)
{
    if (c < 0x80)
        out += (char)c;
    else if (c < 0x800)
    {
        out += (char)(0xC0 | (c >> 6));
        out += (char)(0x80 | (c & 0x3F));
    }
    else if (c < 0x10000)
    {
        out += (char)(0xE0 | (c >> 12));
        out += (char)(0x80 | ((c >> 6) & 0x3F));
        out += (char)(0x80 | (c & 0x3F));
    }
    else
    {
        out += (char)(0xF0 | (c >> 18));
        out += (char)(0x80 | ((c >> 12) & 0x3F));
        out += (char)(0x80 | ((c >> 6) & 0x3F));
        out += (char)(0x80 | (c & 0x3F));
    }
}

// A banner title: UTF-16, up to 128 units, zero-padded; lines split by '\n'.
std::string TitleToUTF8(const char16_t* title)
{
    std::string out;
    for (int i = 0; i < 128 && title[i]; i++)
    {
        u32 c = title[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < 128 && title[i + 1] >= 0xDC00 && title[i + 1] < 0xE000)
        {
            c = 0x10000 + ((c - 0xD800) << 10) + (title[i + 1] - 0xDC00);
            i++;
        }
        if (c == '\r')
            continue;
        AppendUTF8(out, c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\n'))
        out.pop_back();
    return out;
}

// The banner's 32x32 icon: 4x4 tiles of 8x8 pixels, 4 bits per pixel (low
// nibble first), and 16 BGR555 colors of which the first is transparent.
void DecodeIcon(const u8* tiles, const u16* palette, u8* rgba)
{
    for (int y = 0; y < 32; y++)
    {
        for (int x = 0; x < 32; x++)
        {
            const int tile = (y / 8) * 4 + x / 8;
            const int pixel = (y % 8) * 8 + (x % 8);
            const u8 byte = tiles[tile * 32 + pixel / 2];
            const int index = (pixel & 1) ? (byte >> 4) : (byte & 0xF);
            u8* out = rgba + (y * 32 + x) * 4;
            if (index == 0)
            {
                out[0] = out[1] = out[2] = out[3] = 0;
                continue;
            }
            const u16 c = palette[index];
            const u8 r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;
            out[0] = (u8)((r << 3) | (r >> 2));
            out[1] = (u8)((g << 3) | (g >> 2));
            out[2] = (u8)((b << 3) | (b >> 2));
            out[3] = 255;
        }
    }
}

// The banner's moving icon. A step has its time in 1/60 s (bits 0-7), its
// picture (8-10) and palette (11-13), and whether it is mirrored, left to
// right (14) and top to bottom (15); 0 ends the list. Null if nothing moves.
std::shared_ptr<const IconAnimation> DecodeAnimation(const std::vector<u8>& raw)
{
    if (raw.size() != kAnimationSize)
        return nullptr;
    const u8* palettes = raw.data() + 8 * 512;
    const u8* steps = palettes + 8 * 32;

    auto anim = std::make_shared<IconAnimation>();
    std::vector<u8> looks; // of the pictures made so far: bits 8-15 of a step
    u32 end = 0;
    for (int i = 0; i < 64; i++)
    {
        u16 step;
        memcpy(&step, steps + i * 2, 2);
        if (!step)
            break;
        const u8 time = step & 0xFF, look = step >> 8;
        if (!time)
            continue;
        const size_t picture = std::find(looks.begin(), looks.end(), look) - looks.begin();
        if (picture == looks.size())
        {
            looks.push_back(look);
            anim->Pixels.resize(looks.size() * 32 * 32 * 4);
            u8* out = anim->Pixels.data() + picture * 32 * 32 * 4;
            u16 palette[16];
            memcpy(palette, palettes + ((look >> 3) & 7) * 32, 32);
            DecodeIcon(raw.data() + (look & 7) * 512, palette, out);
            u32 row[32];
            if (look & 0x40)
            {
                for (int y = 0; y < 32; y++)
                {
                    memcpy(row, out + y * sizeof(row), sizeof(row));
                    std::reverse(row, row + 32);
                    memcpy(out + y * sizeof(row), row, sizeof(row));
                }
            }
            if (look & 0x80)
            {
                for (int y = 0; y < 16; y++)
                    std::swap_ranges(out + y * sizeof(row), out + (y + 1) * sizeof(row), out + (31 - y) * sizeof(row));
            }
        }
        end += time;
        anim->Steps.push_back({(u16)picture, (u16)end});
    }
    if (looks.size() < 2)
        return nullptr;
    anim->Pictures = (int)looks.size();
    return anim;
}

// A ROM's header and banner, read through read(offset, buffer, length),
// which returns the count read: from a file, or from a ROM in a zip.
using ReadFn = std::function<size_t(u64 offset, void* out, size_t len)>;

bool ReadRom(const ReadFn& read, u64 size, RomInfo& info, RawIcons& raw)
{
    info = RomInfo();
    info.FileSize = size;

    u8 header[0x200];
    if (read(0, header, sizeof(header)) != sizeof(header))
        return false;
    info.Valid = true;
    memcpy(info.GameCode, header + 0x0C, 4);
    for (int i = 0; i < 4; i++)
        if ((u8)info.GameCode[i] < 0x20 || (u8)info.GameCode[i] > 0x7E)
            info.GameCode[i] = '?';
    info.DSi = (header[0x12] & 0x02) != 0;

    u32 bannerOffset = 0;
    memcpy(&bannerOffset, header + 0x68, 4);
    if (bannerOffset >= 0x200 && bannerOffset + 0x840 <= size)
    {
        melonDS::NDSBanner banner;
        memset(&banner, 0, sizeof(banner));
        const size_t got = read(bannerOffset, &banner, sizeof(banner));
        if (got >= 0x840)
        {
            int titles = 6;
            if (banner.Version >= 0x0002 && got >= 0x940) titles = 7;
            if (banner.Version >= 0x0003 && got >= 0xA40) titles = 8;
            const char16_t* all[RomInfo::Languages] = {
                banner.JapaneseTitle, banner.EnglishTitle, banner.FrenchTitle, banner.GermanTitle,
                banner.ItalianTitle, banner.SpanishTitle, banner.ChineseTitle, banner.KoreanTitle,
            };
            for (int i = 0; i < titles; i++)
                info.Titles[i] = TitleToUTF8(all[i]);

            memcpy(raw.Icon, banner.Icon, 512);
            memcpy(raw.Icon + 512, banner.Palette, 32);
            DecodeIcon(banner.Icon, banner.Palette, info.Icon);
            info.HasIcon = true;

            // Only with the right checksum: homebrew and changed ROMs can
            // have anything there.
            const u8* moving = &banner.DSiIcon[0][0];
            if (banner.Version == 0x0103 && got == sizeof(banner) &&
                melonDS::CRC16(moving, kAnimationSize, 0xFFFF) == banner.CRC16[3])
            {
                raw.Animation.assign(moving, moving + kAnimationSize);
                info.Animation = DecodeAnimation(raw.Animation);
                if (!info.Animation)
                    raw.Animation.clear();
            }
        }
    }
    return true;
}

bool ReadRomFile(const std::string& path, u64 size, RomInfo& info, RawIcons& raw)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
    {
        info = RomInfo();
        info.FileSize = size;
        return false;
    }
    const bool ok = ReadRom([&](u64 offset, void* out, size_t len) -> size_t {
        return fseeko(f, (off_t)offset, SEEK_SET) == 0 ? fread(out, 1, len, f) : 0;
    }, size, info, raw);
    fclose(f);
    return ok;
}

bool ReadRomInZip(Archive::Zip& zip, const std::string& inner, RomInfo& info, RawIcons& raw)
{
    Archive::Member m;
    if (!zip.Find(inner, m))
    {
        info = RomInfo();
        return false;
    }
    return ReadRom([&](u64 offset, void* out, size_t len) { return zip.ReadAt(inner, offset, out, len); },
                   m.Size, info, raw);
}

bool FileStat(const std::string& path, u64& size, u64& mtime)
{
    struct stat st;
    if (stat(path.c_str(), &st) != 0)
        return false;
    size = (u64)st.st_size;
    mtime = (u64)st.st_mtime;
    return true;
}

}

RomInfoCache::RomInfoCache() = default;

RomInfoCache::~RomInfoCache() = default;

void RomInfoCache::Start()
{
    if (Started)
        return;
    mutexInit(&Lock);
    condvarInit(&Wake);
    LoadFile();

    Quit = false;
    const int core = BackgroundCore();
    Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kThreadPriority, core);
    if (R_SUCCEEDED(rc))
    {
        rc = threadStart(&Worker);
        if (R_FAILED(rc))
            threadClose(&Worker);
    }
    if (R_FAILED(rc))
    {
        LogPrint("romlist: cannot start the ROM info thread (0x%x); no icons or titles\n", rc);
        return;
    }
    Started = true;
    RegisterThread("rominfo", Worker.handle, core);
}

void RomInfoCache::Stop()
{
    if (Started)
    {
        mutexLock(&Lock);
        Quit = true;
        condvarWakeAll(&Wake);
        mutexUnlock(&Lock);
        UnregisterThread(Worker.handle);
        threadWaitForExit(&Worker);
        threadClose(&Worker);
        Started = false;
    }
    SaveFile();
}

void RomInfoCache::ThreadEntry(void* arg)
{
    static_cast<RomInfoCache*>(arg)->Run();
}

void RomInfoCache::Run()
{
    for (;;)
    {
        mutexLock(&Lock);
        while (!Quit && Pending.empty())
        {
            // Idle: no zip stays open, and a good moment to keep the cache
            // file up to date.
            if (WorkerZip)
            {
                mutexUnlock(&Lock);
                WorkerZip.reset();
                mutexLock(&Lock);
                continue;
            }
            if (Dirty)
            {
                mutexUnlock(&Lock);
                SaveFile();
                mutexLock(&Lock);
                continue;
            }
            condvarWait(&Wake, &Lock);
        }
        if (Quit)
        {
            mutexUnlock(&Lock);
            return;
        }
        std::string path = std::move(Pending.front());
        Pending.pop_front();
        Queued.erase(path);
        mutexUnlock(&Lock);

        Process(path);
    }
}

Archive::Zip* RomInfoCache::OpenZip(const std::string& path, u64 size, u64 mtime)
{
    if (WorkerZip && WorkerZip->IsOpen() && WorkerZip->Path() == path && WorkerZipSize == size &&
        WorkerZipTime == mtime)
        return WorkerZip.get();
    WorkerZip = std::make_unique<Archive::Zip>();
    WorkerZipSize = size;
    WorkerZipTime = mtime;
    if (!WorkerZip->Open(path))
    {
        LogPrint("romlist: %s: %s\n", path.c_str(), Archive::ErrorName(WorkerZip->LastError()));
        return nullptr;
    }
    return WorkerZip.get();
}

void RomInfoCache::Process(const std::string& path)
{
    std::string zipPath, inner;
    const bool member = Archive::Split(path, zipPath, inner);
    const bool zipFile = !member && Archive::IsZipName(path);
    u64 size = 0, mtime = 0;
    const bool exists = FileStat(member ? zipPath : path, size, mtime);

    mutexLock(&Lock);
    auto it = Entries.find(path);
    if (it != Entries.end() && exists && it->second.StatSize == size && it->second.MTime == mtime)
    {
        it->second.Verified = true;
        mutexUnlock(&Lock);
        return;
    }
    mutexUnlock(&Lock);

    Entry entry;
    entry.StatSize = size;
    entry.MTime = mtime;
    entry.Verified = true;
    // A zip with one ROM: that ROM's entry too, so that the list can show it
    // as the game at once.
    std::string singlePath;
    Entry single;
    if (exists && member)
    {
        if (Archive::Zip* zip = OpenZip(zipPath, size, mtime))
            ReadRomInZip(*zip, inner, entry.Info, entry.Raw);
    }
    else if (exists && zipFile)
    {
        entry.Info.IsZip = true;
        entry.Info.FileSize = size;
        entry.Info.ZipRoms = -1;
        if (Archive::Zip* zip = OpenZip(path, size, mtime))
        {
            const std::vector<Archive::Member> roms = zip->Roms();
            entry.Info.ZipRoms = (int)roms.size();
            if (!roms.empty())
                entry.Info.ZipFirst = roms[0].Name;
            if (roms.size() == 1)
            {
                singlePath = Archive::Join(path, roms[0].Name);
                single.StatSize = size;
                single.MTime = mtime;
                single.Verified = true;
                ReadRomInZip(*zip, roms[0].Name, single.Info, single.Raw);
            }
        }
    }
    else if (exists)
    {
        ReadRomFile(path, size, entry.Info, entry.Raw);
    }
    else
    {
        entry.Info.FileSize = size;
    }

    mutexLock(&Lock);
    Entries[path] = entry;
    if (!singlePath.empty())
        Entries[singlePath] = single;
    Dirty = true;
    mutexUnlock(&Lock);
    Gen.fetch_add(1, std::memory_order_acq_rel);
}

void RomInfoCache::Enqueue(const std::string& path, bool front)
{
    if (Queued.count(path))
    {
        if (!front)
            return;
        auto it = std::find(Pending.begin(), Pending.end(), path);
        if (it != Pending.end())
            Pending.erase(it);
    }
    else
    {
        Queued.insert(path);
    }
    if (front)
        Pending.push_front(path);
    else
        Pending.push_back(path);
    condvarWakeOne(&Wake);
}

std::string RomInfoCache::PathOfCode(const std::string& code)
{
    if (!Started)
        return "";

    std::string found; // the first by name, the same each time
    mutexLock(&Lock);
    for (const auto& [path, entry] : Entries)
        if (entry.Info.Valid && !entry.Info.IsZip && code == entry.Info.GameCode && (found.empty() || path < found))
            found = path;
    mutexUnlock(&Lock);
    return found;
}

bool RomInfoCache::Get(const std::string& path, RomInfo& out)
{
    if (!Started)
        return false;

    mutexLock(&Lock);
    auto it = Entries.find(path);
    if (it != Entries.end())
    {
        out = it->second.Info;
        if (!it->second.Verified)
            Enqueue(path, false);
        mutexUnlock(&Lock);
        return true;
    }
    Enqueue(path, true);
    mutexUnlock(&Lock);
    return false;
}

bool RomInfoCache::Look(const std::string& path, const std::function<void(const RomInfo&)>& look)
{
    if (!Started)
        return false;
    mutexLock(&Lock);
    auto it = Entries.find(path);
    const bool known = it != Entries.end();
    if (known)
        look(it->second.Info);
    mutexUnlock(&Lock);
    return known;
}

void RomInfoCache::Queue(const std::vector<std::string>& paths)
{
    if (!Started)
        return;
    mutexLock(&Lock);
    for (const std::string& p : paths)
    {
        auto it = Entries.find(p);
        if (it == Entries.end() || !it->second.Verified)
            Enqueue(p, false);
    }
    mutexUnlock(&Lock);
}

// romcache.bin: the magic, a record count, then per record the path, the
// file's size and time when read, the ROM's size, flags, game code, the 8
// titles, (with an icon) its raw tiles and palette, (when it moves) the
// banner's DSi part and (for a zip) its ROM count and the first one's name.
// Lengths are u16, numbers little-endian.
void RomInfoCache::LoadFile()
{
    FILE* f = fopen(CachePath().c_str(), "rb");
    if (!f)
        return;

    auto readU16 = [&](u16& v) { return fread(&v, 2, 1, f) == 1; };
    auto readString = [&](std::string& s) {
        u16 len = 0;
        if (!readU16(len))
            return false;
        s.resize(len);
        return len == 0 || fread(s.data(), 1, len, f) == len;
    };

    char magic[8];
    u32 count = 0;
    if (fread(magic, 1, 8, f) != 8 || memcmp(magic, kMagic, 8) != 0 || fread(&count, 4, 1, f) != 1)
    {
        fclose(f);
        LogPrint("romlist: %s is not a ROM info cache of this version; starting afresh\n", CachePath().c_str());
        return;
    }

    u32 loaded = 0;
    for (u32 i = 0; i < count; i++)
    {
        std::string path;
        Entry e;
        u8 flags = 0;
        if (!readString(path) || fread(&e.StatSize, 8, 1, f) != 1 || fread(&e.MTime, 8, 1, f) != 1 ||
            fread(&e.Info.FileSize, 8, 1, f) != 1 || fread(&flags, 1, 1, f) != 1 ||
            fread(e.Info.GameCode, 1, 4, f) != 4)
            break;
        e.Info.Valid = flags & 1;
        e.Info.HasIcon = flags & 2;
        e.Info.DSi = flags & 4;
        e.Info.IsZip = flags & 8;
        bool ok = true;
        for (int t = 0; t < RomInfo::Languages && ok; t++)
            ok = readString(e.Info.Titles[t]);
        if (ok && e.Info.HasIcon)
        {
            ok = fread(e.Raw.Icon, 1, sizeof(e.Raw.Icon), f) == sizeof(e.Raw.Icon);
            if (ok)
            {
                u16 palette[16];
                memcpy(palette, e.Raw.Icon + 512, 32);
                DecodeIcon(e.Raw.Icon, palette, e.Info.Icon);
            }
        }
        if (ok && (flags & 16))
        {
            e.Raw.Animation.resize(kAnimationSize);
            ok = fread(e.Raw.Animation.data(), 1, kAnimationSize, f) == kAnimationSize;
            if (ok)
                e.Info.Animation = DecodeAnimation(e.Raw.Animation);
        }
        if (ok && e.Info.IsZip)
        {
            s32 roms = 0;
            ok = fread(&roms, 4, 1, f) == 1 && readString(e.Info.ZipFirst);
            e.Info.ZipRoms = roms;
        }
        if (!ok)
            break;
        Entries[path] = e;
        loaded++;
    }
    fclose(f);
    LogPrint("romlist: %u ROMs from the cache\n", loaded);
}

void RomInfoCache::SaveFile()
{
    // A copy, so that the file is written without holding the lock.
    std::vector<std::pair<std::string, Entry>> copy;
    mutexLock(&Lock);
    if (!Dirty)
    {
        mutexUnlock(&Lock);
        return;
    }
    copy.reserve(Entries.size());
    for (const auto& kv : Entries)
        copy.push_back(kv);
    Dirty = false;
    mutexUnlock(&Lock);

    const std::string path = CachePath();
    const std::string temp = path + ".new";
    FILE* f = fopen(temp.c_str(), "wb");
    if (!f)
    {
        LogPrint("romlist: cannot write %s\n", temp.c_str());
        return;
    }
    auto writeU16 = [&](u16 v) { fwrite(&v, 2, 1, f); };
    auto writeString = [&](const std::string& s) {
        const u16 len = (u16)std::min<size_t>(s.size(), 0xFFFF);
        writeU16(len);
        fwrite(s.data(), 1, len, f);
    };

    fwrite(kMagic, 1, 8, f);
    const u32 count = (u32)copy.size();
    fwrite(&count, 4, 1, f);
    for (const auto& [p, e] : copy)
    {
        writeString(p);
        fwrite(&e.StatSize, 8, 1, f);
        fwrite(&e.MTime, 8, 1, f);
        fwrite(&e.Info.FileSize, 8, 1, f);
        const u8 flags = (e.Info.Valid ? 1 : 0) | (e.Info.HasIcon ? 2 : 0) | (e.Info.DSi ? 4 : 0) |
                         (e.Info.IsZip ? 8 : 0) | (e.Info.Animation ? 16 : 0);
        fwrite(&flags, 1, 1, f);
        fwrite(e.Info.GameCode, 1, 4, f);
        for (int t = 0; t < RomInfo::Languages; t++)
            writeString(e.Info.Titles[t]);
        if (e.Info.HasIcon)
            fwrite(e.Raw.Icon, 1, sizeof(e.Raw.Icon), f);
        if (e.Info.Animation)
            fwrite(e.Raw.Animation.data(), 1, kAnimationSize, f);
        if (e.Info.IsZip)
        {
            const s32 roms = e.Info.ZipRoms;
            fwrite(&roms, 4, 1, f);
            writeString(e.Info.ZipFirst);
        }
    }
    const bool ok = fflush(f) == 0;
    fclose(f);
    if (!ok)
    {
        remove(temp.c_str());
        return;
    }
    remove(path.c_str());
    if (rename(temp.c_str(), path.c_str()) != 0)
        LogPrint("romlist: cannot replace %s\n", path.c_str());
}

}
