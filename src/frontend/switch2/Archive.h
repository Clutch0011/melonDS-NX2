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

#ifndef SWITCH2_ARCHIVE_H
#define SWITCH2_ARCHIVE_H

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <switch/types.h>

namespace Switch2
{

// DS ROMs inside .zip files (stored or deflated), read with miniz. The zip
// is only read: saves and the rest go next to it (PathForROM in Util.h).
//
// A ROM in a zip has the path "sdmc:/roms/pack.zip|sub/Game.nds", the
// syntax of the Qt frontend: the zip's path ends at the first '|', which
// FAT and exFAT file names cannot hold, and the rest is the name in the zip.
namespace Archive
{

constexpr char kSeparator = '|';

// A file name or path that ends in .zip (any case).
bool IsZipName(const std::string& name);
// A file name or path that ends in .nds, .dsi, .srl or .ids (any case).
bool IsRomName(const std::string& name);
// A file name or path that ends in .gba or .agb (any case): GBA ROMs, for
// the GBA slot.
bool IsGbaName(const std::string& name);
// A path to a file in a zip ("pack.zip|Game.nds").
bool IsMember(const std::string& path);
// Splits a member's path; false (and both empty) when path is not one.
bool Split(const std::string& path, std::string& zip, std::string& inner);
std::string Join(const std::string& zip, const std::string& inner);

enum class Error
{
    None,
    CannotOpen,  // the zip cannot be opened or read
    NotZip,      // not a zip miniz can read
    NoMember,    // no file of that name in it
    Unsupported, // compressed with another method than deflate, or encrypted
    TooLarge,    // over the limit given
    NoMemory,
    Damaged,     // the data does not inflate or its CRC does not match
};
const char* ErrorName(Error error);

struct Member
{
    std::string Name; // in the zip, with its folders ("sub/Game.nds")
    u64 Size = 0;     // uncompressed
    u64 Packed = 0;   // compressed
    u16 Method = 0;   // 0 stored, 8 deflate
};

// Where the last ReadAll spent its time, in microseconds.
struct ReadStats
{
    u64 TotalUS = 0;
    u64 AllocUS = 0;    // the memory for the data
    u64 ReadUS = 0;     // reading the zip (fseeko and fread)
    u64 InflateUS = 0;  // the rest of miniz's work: decompressing
    u64 CrcUS = 0;      // checking the data's CRC-32
    u64 ProgressUS = 0; // in the progress callback
    u64 Reads = 0, Seeks = 0, ReadBytes = 0, ProgressCalls = 0;
};

// One open zip, for several reads. Not for use by two threads at once.
class Zip
{
public:
    Zip();
    ~Zip();
    Zip(const Zip&) = delete;
    Zip& operator=(const Zip&) = delete;

    bool Open(const std::string& path);
    void Close();
    bool IsOpen() const;
    const std::string& Path() const { return ZipPath; }
    // Why the last call failed.
    Error LastError() const { return Last; }

    // The DS ROMs in it (by their names' extensions), in the zip's order.
    std::vector<Member> Roms() { return Members(IsRomName); }
    // The files whose names pass the test, in the zip's order.
    std::vector<Member> Members(bool (*accept)(const std::string& name));
    // A member's details; false if there is no file of that name.
    bool Find(const std::string& inner, Member& out);

    // Up to len bytes of a member's data from offset (uncompressed): the
    // count read, short at its end. A stored member is read in place; a
    // deflated one is inflated up to offset first.
    size_t ReadAt(const std::string& inner, u64 offset, void* out, size_t len);

    // The whole member into memory, refused over maxSize bytes. progress
    // (when set) is called as the zip is read, with the compressed bytes
    // read so far and in all.
    bool ReadAll(const std::string& inner, std::unique_ptr<u8[]>& data, u64& length, u64 maxSize,
                 const std::function<void(u64 done, u64 total)>& progress);
    const ReadStats& LastReadStats() const { return Stats; }

private:
    struct State;
    bool Locate(const std::string& inner, u32& index);
    bool DataOffset(u32 index, u64& offset);

    std::unique_ptr<State> S;
    std::string ZipPath;
    Error Last = Error::None;
    ReadStats Stats;
};

}

}

#endif
