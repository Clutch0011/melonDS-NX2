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

#include "RomHash.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>

#include "rc_consoles.h"
#include "rc_hash.h"

#include "Archive.h"
#include "CRC32.h"
#include "Log.h"
#include "MemConstants.h"
#include "Util.h"

using namespace melonDS;

namespace Switch2
{

namespace
{

// The ROM as rcheevos reads it (rc_hash_nintendo_ds): a few parts, each of
// them once from the card and then from memory.
class Rom
{
public:
    ~Rom()
    {
        if (File)
            fclose(File);
    }

    bool Open(const std::string& path)
    {
        std::string zip;
        if (Archive::Split(path, zip, Inner))
            return Zip.Open(zip);
        File = fopen(path.c_str(), "rb");
        return File != nullptr;
    }

    // len bytes from offset, fewer at the end.
    std::vector<u8>& Part(u64 offset, size_t len)
    {
        std::vector<u8>& part = Parts[offset];
        if (part.size() >= len || Ends.count(offset))
            return part;
        part.resize(len);
        size_t got = 0;
        if (!File)
            got = Zip.ReadAt(Inner, offset, part.data(), len);
        else if (fseeko(File, (off_t)offset, SEEK_SET) == 0)
            got = fread(part.data(), 1, len, File);
        part.resize(got);
        if (got < len)
            Ends[offset] = true;
        return part;
    }

    s64 Position = 0;

private:
    FILE* File = nullptr;
    Archive::Zip Zip;
    std::string Inner;
    std::map<u64, std::vector<u8>> Parts;
    std::map<u64, bool> Ends; // the file has no more there
};

// rcheevos opens the file by its path. Here it is open already.
Rom* Opened = nullptr;

std::string Hash(Rom& rom)
{
    rc_hash_iterator_t iterator;
    rc_hash_initialize_iterator(&iterator, "game.nds", nullptr, 0);
    rc_hash_filereader_t& reader = iterator.callbacks.filereader;
    reader.open = [](const char*) -> void* { return Opened; };
    reader.seek = [](void* handle, int64_t offset, int) { static_cast<Rom*>(handle)->Position = offset; }; // SEEK_SET only
    reader.tell = [](void* handle) -> int64_t { return static_cast<Rom*>(handle)->Position; };
    reader.read = [](void* handle, void* out, size_t len) -> size_t {
        Rom& rom = *static_cast<Rom*>(handle);
        const std::vector<u8>& part = rom.Part((u64)rom.Position, len);
        const size_t got = std::min(len, part.size());
        memcpy(out, part.data(), got);
        rom.Position += got;
        return got;
    };
    reader.close = [](void*) {};
    Opened = &rom;
    char hash[33] = {};
    const bool ok = rc_hash_generate(hash, RC_CONSOLE_NINTENDO_DS, &iterator) != 0;
    Opened = nullptr;
    rc_hash_destroy_iterator(&iterator);
    return ok ? hash : "";
}

// The cipher of the secure area, as in the core's NDSCart.cpp (KEY1), whose
// functions belong to a console.
class Key1
{
public:
    Key1(const u8* bios7, u32 idCode, int level)
    {
        memcpy(Table.data(), bios7 + 0x30, sizeof(Table));
        u32 code[3] = {idCode, idCode >> 1, idCode << 1};
        Apply(code);
        Apply(code);
        if (level < 3)
            return;
        code[1] <<= 1;
        code[2] >>= 1;
        Apply(code);
    }

    void Decrypt(u32* data) const { Run(data, 0x11, -1); }

private:
    void Run(u32* data, int first, int step) const
    {
        u32 y = data[0], x = data[1];
        int i = first;
        for (int round = 0; round < 16; round++, i += step)
        {
            const u32 z = Table[i] ^ x;
            x = Table[0x012 + (z >> 24)];
            x += Table[0x112 + ((z >> 16) & 0xFF)];
            x ^= Table[0x212 + ((z >> 8) & 0xFF)];
            x += Table[0x312 + (z & 0xFF)];
            x ^= y;
            y = z;
        }
        data[0] = x ^ Table[i];
        data[1] = y ^ Table[i + step];
    }

    void Apply(u32* code)
    {
        Run(&code[1], 0, 1);
        Run(&code[0], 0, 1);
        for (int i = 0; i <= 0x11; i++)
            Table[i] ^= __builtin_bswap32(code[i % 2]);
        u32 pair[2] = {0, 0};
        for (int i = 0; i <= 0x410; i += 2)
        {
            Run(pair, 0, 1);
            Table[i] = pair[1];
            Table[i + 1] = pair[0];
        }
    }

    std::array<u32, 0x412> Table;
};

// As NDSCartSlot::DecryptSecureArea; false when it did not come out right.
bool DecryptSecureArea(u8* area, u32 idCode, const std::string& bios7Path)
{
    std::array<u8, ARM7BIOSSize> bios;
    FILE* f = bios7Path.empty() ? nullptr : fopen(bios7Path.c_str(), "rb");
    if (!f)
        return false;
    const bool read = fread(bios.data(), bios.size(), 1, f) == 1;
    fclose(f);
    if (!read || CRC32(bios.data(), (int)bios.size()) != ARM7BIOSCRC32)
        return false;

    u32 plain[0x800 / 4];
    memcpy(plain, area, sizeof(plain));
    Key1(bios.data(), idCode, 2).Decrypt(plain);
    const Key1 key(bios.data(), idCode, 3);
    for (size_t i = 0; i < std::size(plain); i += 2)
        key.Decrypt(&plain[i]);
    if (memcmp(plain, "encryObj", 8) != 0)
        return false;
    plain[0] = plain[1] = 0xE7FFDEFF;
    memcpy(area, plain, sizeof(plain));
    return true;
}

}

std::vector<std::string> HashesOfRom(const std::string& romPath, const std::string& bios7)
{
    const u64 start = TimeUS();
    std::vector<std::string> hashes;
    Rom rom;
    if (!rom.Open(romPath))
        return hashes;
    if (std::string hash = Hash(rom); !hash.empty())
        hashes.push_back(std::move(hash));
    if (hashes.empty())
        return hashes;

    // As Emulator::LoadROM and HashDecrypted.
    const std::vector<u8>& header = rom.Part(0, 0x200);
    u32 idCode, arm9;
    memcpy(&idCode, &header[0x0C], 4);
    memcpy(&arm9, &header[0x20], 4);
    if (arm9 >= 0x4000 && arm9 < 0x8000)
    {
        std::vector<u8>& code = rom.Part(arm9, 0x800);
        u32 first = 0;
        if (code.size() >= 4)
            memcpy(&first, code.data(), 4);
        if (first != 0xE7FFDEFF && first != 0 && code.size() >= 0x800 && DecryptSecureArea(code.data(), idCode, bios7))
            hashes.push_back(Hash(rom));
    }
    LogPrint("rom: hash %s%s%s of a file, in %.0f ms\n", hashes[0].c_str(), hashes.size() > 1 ? ", decrypted " : "",
             hashes.size() > 1 ? hashes[1].c_str() : "", (TimeUS() - start) / 1000.0);
    return hashes;
}

}
