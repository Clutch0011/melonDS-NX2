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

#include "Updater.h"

#include "Log.h"
#include "Util.h"

#include <algorithm>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <memory>
#include <new>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace Switch2
{

namespace
{

constexpr const char* kAppName = "melonDS NX2"; // in the .nro (nx_generate_nacp in CMakeLists.txt)
// The parts of its NACP that are read (libnx's NacpStruct, whose member names
// differ between the devkits' versions): the first language's name and the
// version.
constexpr u64 kNacpSize = 0x4000, kNacpName = 0, kNacpVersion = 0x3060;
constexpr size_t kNacpNameLength = 0x200, kNacpVersionLength = 0x10;
constexpr u64 kMaxFileSize = 256 * 1024 * 1024;
constexpr u64 kSpareRoom = 8 * 1024 * 1024;
constexpr size_t kPiece = 1024 * 1024; // of the file, to and from the card

constexpr size_t kStackSize = 0x40000; // curl
constexpr int kPriority = 0x3B;        // as ReleaseFeed's

// The bar: how much of it each part is, about as long as they take.
constexpr float kDownloadPart = 0.75f, kWritePart = 0.17f;

// What is under way: this line, the app's path, that of the version before,
// the new version, and the last line, without which it was cut off.
constexpr const char* kRecordName = "update.txt";
constexpr const char* kRecordHead = "melonDS NX2 update 1";
constexpr const char* kRecordEnd = "end";

struct Record
{
    std::string Target, Old, Version;
};

long long SizeOf(const std::string& path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) ? (long long)st.st_size : -1;
}

// Not an .nro by its name, so that nothing lists it.
std::string NewName(const std::string& path) { return path + ".nx2new"; }

// One path can be written in several ways ("sdmc:/a//b", "/a/B").
bool SamePath(const std::string& a, const std::string& b)
{
    auto plain = [](const std::string& path) {
        std::string s = path.compare(0, 5, "sdmc:") == 0 ? path.substr(5) : path;
        for (size_t i; (i = s.find("//")) != std::string::npos;)
            s.erase(i, 1);
        return s;
    };
    return strcasecmp(plain(a).c_str(), plain(b).c_str()) == 0;
}

bool WriteAll(int file, const void* data, size_t length)
{
    const u8* p = static_cast<const u8*>(data);
    while (length > 0)
    {
        const ssize_t wrote = write(file, p, length);
        if (wrote <= 0)
            return false;
        p += wrote;
        length -= (size_t)wrote;
    }
    return true;
}

bool ReadAll(int file, void* data, size_t length)
{
    u8* p = static_cast<u8*>(data);
    while (length > 0)
    {
        const ssize_t got = read(file, p, length);
        if (got <= 0)
            return false;
        p += got;
        length -= (size_t)got;
    }
    return true;
}

bool ReadRecord(Record& record)
{
    FILE* f = fopen(DataPath(kRecordName).c_str(), "r");
    if (!f)
        return false;
    std::string lines[5];
    char line[1200];
    int count = 0;
    while (count < 5 && fgets(line, sizeof(line), f))
    {
        line[strcspn(line, "\r\n")] = '\0';
        lines[count++] = line;
    }
    const bool whole = !ferror(f);
    fclose(f);
    if (count != 5 || lines[0] != kRecordHead || lines[4] != kRecordEnd || lines[1].empty() || lines[2].empty())
    {
        // Cut off while it was written, which is before any file is moved.
        LogPrint("update: %s cannot be used%s\n", kRecordName, whole ? "; removed" : ", the card cannot be read");
        if (whole)
            remove(DataPath(kRecordName).c_str());
        return false;
    }
    record = {lines[1], lines[2], lines[3]};
    return true;
}

bool WriteRecord(const Record& record)
{
    const std::string text = std::string(kRecordHead) + "\n" + record.Target + "\n" + record.Old + "\n" +
                             record.Version + "\n" + kRecordEnd + "\n";
    const std::string path = DataPath(kRecordName);
    const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (file < 0)
        return false;
    const bool ok = WriteAll(file, text.data(), text.size());
    fsync(file); // before the renames; its result does not matter (Config::Save)
    return close(file) == 0 && ok && SizeOf(path) == (long long)text.size();
}

void RemoveRecord()
{
    remove(DataPath(kRecordName).c_str());
}

std::string HashText(Sha256Context& context)
{
    u8 digest[SHA256_HASH_SIZE];
    sha256ContextGetHash(&context, digest);
    char text[2 * SHA256_HASH_SIZE + 1];
    for (int i = 0; i < SHA256_HASH_SIZE; i++)
        snprintf(text + 2 * i, 3, "%02x", digest[i]);
    return text;
}

}

Updater::Updater(const std::string& ownPath) : Own(ownPath)
{
}

int Updater::CompareVersions(const std::string& a, const std::string& b)
{
    size_t i = 0, k = 0;
    auto number = [](const std::string& s, size_t& at) {
        u64 n = 0;
        while (at < s.size() && isdigit((unsigned char)s[at]))
            n = std::min<u64>(n * 10 + (s[at++] - '0'), 1u << 30);
        if (at + 1 < s.size() && s[at] == '.' && isdigit((unsigned char)s[at + 1]))
            at++;
        return n;
    };
    auto more = [](const std::string& s, size_t at) { return at < s.size() && isdigit((unsigned char)s[at]); };
    while (more(a, i) || more(b, k))
    {
        const u64 x = number(a, i), y = number(b, k); // 0 past the end: "5" is "5.0"
        if (x != y)
            return x < y ? -1 : 1;
    }
    const std::string restA = a.substr(i), restB = b.substr(k);
    if (restA.empty() || restB.empty())
        return (int)restA.empty() - (int)restB.empty();
    return restA.compare(restB);
}

const Release* Updater::Newer(const ReleaseList& list)
{
    const Release* best = nullptr;
    for (const Release& r : list)
    {
        // Without its SHA-256 the file could not be checked.
        const bool file = !r.FileUrl.empty() && r.FileSha256.size() == 2 * SHA256_HASH_SIZE && r.FileSize > 0 &&
                          r.FileSize <= kMaxFileSize;
        if (r.Prerelease || !file || !isdigit((unsigned char)r.Version[0]))
            continue;
        if (CompareVersions(r.Version, best ? best->Version : MELONDS_NX2_VERSION) > 0)
            best = &r;
    }
    return best;
}

bool Updater::ReadNro(const Reader& read, u64 fileSize, NroInfo& out)
{
    out = NroInfo();
    struct
    {
        NroStart Start;
        NroHeader Header;
    } head;
    if (fileSize < sizeof(head) || !read(0, &head, sizeof(head)) || head.Header.magic != NROHEADER_MAGIC)
        return false;
    const u64 size = head.Header.size;
    if (size < sizeof(head) || size > fileSize)
        return false;
    for (const NroSegment& segment : head.Header.segments)
        if (segment.file_off > size || segment.size > size - segment.file_off)
            return false;

    // The record libounce adds after libnx's own blocks ("LNY0", "LNY1", ...)
    // behind MOD0, 12 bytes each (nro.h, NroOunceInfo).
    u32 mod[(0x1C + 8 * 12) / 4] = {};
    const u64 at = head.Start.mod_offset;
    if (at <= size && size - at >= sizeof(mod) && read(at, mod, sizeof(mod)) && memcmp(mod, "MOD0", 4) == 0)
        for (size_t i = 0x1C / 4; i + 3 <= sizeof(mod) / 4; i += 3)
        {
            if (memcmp(&mod[i], "OUN0", 4) == 0)
                out.Switch2 = mod[i + 1] == 2;
            if (memcmp(&mod[i], "LNY", 3) != 0)
                break;
        }

    // Its name and version, as the homebrew menu shows them.
    NroAssetHeader assets;
    char name[kNacpNameLength + 1] = {}, version[kNacpVersionLength + 1] = {};
    const u64 rest = fileSize - size;
    if (rest < sizeof(assets) || !read(size, &assets, sizeof(assets)) || assets.magic != NROASSETHEADER_MAGIC ||
        assets.nacp.size < kNacpSize || assets.nacp.offset > rest ||
        assets.nacp.size > rest - assets.nacp.offset || assets.icon.offset > rest ||
        assets.icon.size > rest - assets.icon.offset)
        return false;
    const u64 nacp = size + assets.nacp.offset;
    if (!read(nacp + kNacpName, name, kNacpNameLength) || !read(nacp + kNacpVersion, version, kNacpVersionLength))
        return false;
    out.Name = name;
    out.Version = version;
    return true;
}

// ---------------------------------------------------------- at the start

Updater::Outcome Updater::Recover(std::string& version)
{
    Record record;
    if (!ReadRecord(record))
    {
        // An update that ended before the app's file was touched.
        if (!Own.empty() && SizeOf(NewName(Own)) >= 0)
        {
            LogPrint("update: the last one was cut off while it was written; %s\n",
                     remove(NewName(Own).c_str()) == 0 ? "removed what was left" : "its file cannot be removed");
        }
        return Outcome::None;
    }
    version = record.Version;

    if (SamePath(Own, record.Old))
    {
        // The new version did not come up, or its file never took this
        // one's place. This one runs, so its file is whole.
        const std::string aside = Own;
        if (SizeOf(record.Target) >= 0 && remove(record.Target.c_str()) != 0)
        {
            LogPrint("update: cannot remove %s (%s)\n", record.Target.c_str(), strerror(errno));
            return Outcome::None;
        }
        if (rename(aside.c_str(), record.Target.c_str()) != 0)
        {
            LogPrint("update: cannot put %s back (%s)\n", aside.c_str(), strerror(errno));
            return Outcome::None;
        }
        Own = record.Target;
        remove(NewName(Own).c_str());
        RemoveRecord();
        LogPrint("update: version %s did not start; %s is back in place\n", version.c_str(), MELONDS_NX2_VERSION);
        return Outcome::PutBack;
    }

    if (!SamePath(Own, record.Target))
        return Outcome::None; // another copy of the app

    if (SizeOf(record.Old) < 0)
    {
        // Cut off just before the app's file was touched, or just after the
        // version before was removed.
        remove(NewName(Own).c_str());
        RemoveRecord();
        return Outcome::None;
    }
    OldPath = record.Old;
    if (version != MELONDS_NX2_VERSION)
        return Outcome::None; // replaced again by hand since
    LogPrint("update: version %s runs for the first time\n", version.c_str());
    return Outcome::Installed;
}

void Updater::MenuReached()
{
    if (OldPath.empty())
        return;
    const u64 start = TimeUS();
    const bool removed = remove(OldPath.c_str()) == 0;
    LogPrint("update: %s %s (%.1f ms)\n", OldPath.c_str(),
             removed ? "removed" : (std::string("cannot be removed: ") + strerror(errno)).c_str(),
             (TimeUS() - start) / 1000.0);
    OldPath.clear();
    if (!removed)
        return; // tried again at the next start
    remove(NewName(Own).c_str());
    RemoveRecord();
}

// --------------------------------------------------------- the main thread

Updater::View Updater::Look()
{
    View view;
    view.Now = Now;
    view.Failed = Failed;
    view.Progress = Progress;
    return view;
}

void Updater::Start(const Release& release)
{
    if (Look().Busy() || Now == Step::Installed)
        return;
    Stop(); // the thread of the last time, which is done
    // Nothing of the update before may be left when this one is recorded.
    MenuReached();
    Wanted = release;
    CancelFlag.Reset();
    Failed = Problem::None;
    Progress = 0;
    Now = Step::Downloading;
    const int core = BackgroundCore();
    Result rc = threadCreate(&Worker, ThreadEntry, this, nullptr, kStackSize, kPriority, core);
    if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&Worker)))
        threadClose(&Worker);
    if (R_FAILED(rc))
    {
        LogPrint("update: cannot start the thread (0x%x)\n", rc);
        Failed = Problem::Download;
        Now = Step::Failed;
        return;
    }
    RegisterThread("update", Worker.handle, core);
    Running = true;
}

void Updater::Cancel()
{
    if (Look().Busy())
        CancelFlag.Cancel();
}

void Updater::Forget()
{
    if (Now == Step::Failed)
        Now = Step::None;
}

void Updater::Stop()
{
    if (!Running)
        return;
    const u64 start = TimeUS();
    const bool busy = Look().Busy();
    // Again every 50 ms, as in ReleaseFeed::Stop.
    do
        CancelFlag.Cancel();
    while (waitSingleHandle(Worker.handle, 50'000'000) == KERNELRESULT(TimedOut));
    threadWaitForExit(&Worker);
    if (busy)
        LogPrint("update: stopped in %.1f ms\n", (TimeUS() - start) / 1000.0);
    UnregisterThread(Worker.handle);
    threadClose(&Worker);
    Running = false;
}

bool Updater::PrepareRestart()
{
    if (!envHasNextLoad())
    {
        LogPrint("update: the loader does not take a next program\n");
        return false;
    }
    const Result rc = envSetNextLoad(Own.c_str(), ("\"" + Own + "\"").c_str());
    LogPrint("update: starting %s next: rc 0x%x\n", Own.c_str(), rc);
    return R_SUCCEEDED(rc);
}

// -------------------------------------------------------------- the worker

void Updater::ThreadEntry(void* arg)
{
    static_cast<Updater*>(arg)->Run();
}

void Updater::Run()
{
    const u64 start = TimeUS();
    LogPrint("update: %s to %s, %llu bytes\n", MELONDS_NX2_VERSION, Wanted.Version.c_str(),
             (unsigned long long)Wanted.FileSize);
    const Problem problem = Install();
    static const char* const kNames[] = {"installed", "the app's own file", "no room", "download", "wrong file", "card"};
    const bool cancelled = problem != Problem::None && Quit();
    LogPrint("update: %s after %.1f s\n", cancelled ? "cancelled" : kNames[(int)problem], (TimeUS() - start) / 1e6);
    Failed = cancelled ? Problem::None : problem;
    Now = problem == Problem::None ? Step::Installed : (cancelled ? Step::None : Step::Failed);
}

Updater::Problem Updater::Install()
{
    // The file to replace must be this app: whatever starts it (a forwarder,
    // another menu) may have given another program's path.
    const long long ownSize = SizeOf(Own);
    const int own = ownSize > 0 ? open(Own.c_str(), O_RDONLY) : -1;
    NroInfo info;
    const bool readable = own >= 0 && ReadNro([own](u64 offset, void* out, size_t length) {
        return lseek(own, (off_t)offset, SEEK_SET) == (off_t)offset && ReadAll(own, out, length);
    }, (u64)ownSize, info);
    if (own >= 0)
        close(own);
    if (!readable || info.Name != kAppName || Own.size() < 5 ||
        strcasecmp(Own.c_str() + Own.size() - 4, ".nro") != 0)
    {
        LogPrint("update: \"%s\" is not this app's file (%lld bytes, \"%s\")\n", Own.c_str(), ownSize,
                 info.Name.c_str());
        return Problem::OwnFile;
    }

    const std::string fresh = NewName(Own);
    remove(fresh.c_str()); // of one that was cut off
    struct statvfs st;
    const size_t device = Own.find(":/");
    if (statvfs(device == std::string::npos ? "/" : Own.substr(0, device + 2).c_str(), &st) == 0)
    {
        const u64 room = (u64)st.f_bavail * st.f_frsize;
        if (room < Wanted.FileSize + kSpareRoom)
        {
            LogPrint("update: %llu bytes free on the card\n", (unsigned long long)room);
            return Problem::NoRoom;
        }
    }

    // In memory first: about twice as fast as to the card at once, and what
    // reaches the card has been checked.
    const std::unique_ptr<u8[]> data(new (std::nothrow) u8[Wanted.FileSize]);
    if (!data)
    {
        LogPrint("update: no memory for the file\n");
        return Problem::Download;
    }
    Problem problem = Download(data.get());
    if (problem != Problem::None)
        return problem;

    const bool whole = ReadNro([&](u64 offset, void* out, size_t length) {
        if (offset > Wanted.FileSize || length > Wanted.FileSize - offset)
            return false;
        memcpy(out, data.get() + offset, length);
        return true;
    }, Wanted.FileSize, info);
    // The version as well: one that says another than its release would be
    // offered again after every start.
    if (!whole || info.Name != kAppName || info.Version != Wanted.Version || !info.Switch2)
    {
        LogPrint("update: not the right file: %s, \"%s\" \"%s\", %s\n", whole ? "an .nro" : "no whole .nro",
                 info.Name.c_str(), info.Version.c_str(), info.Switch2 ? "Switch 2" : "not for the Switch 2");
        return Problem::WrongFile;
    }

    Now = Step::Writing;
    problem = Write(fresh, data.get());
    if (problem == Problem::None)
        problem = Quit() ? Problem::Card : Replace(fresh);
    if (problem != Problem::None)
        remove(fresh.c_str());
    return problem;
}

Updater::Problem Updater::Download(u8* data)
{
    Sha256Context hash;
    sha256ContextCreate(&hash);
    u64 done = 0;

    Http::Client client;
    Http::Request request;
    Http::Response response;
    request.Url = Wanted.FileUrl;
    request.MaxBytes = Wanted.FileSize;
    request.Cancel = &CancelFlag;
    request.Write = [&](const void* piece, size_t length) {
        memcpy(data + done, piece, length); // MaxBytes keeps it inside
        sha256ContextUpdate(&hash, piece, length);
        done += length;
        Progress = kDownloadPart * done / Wanted.FileSize;
        return true;
    };
    client.Perform(request, response);
    LogPrint("update: HTTP %ld, curl %d%s%s, %llu bytes in %.0f ms (%ld redirects)\n", response.Status, response.Curl,
             response.Error.empty() ? "" : ": ", response.Error.c_str(), (unsigned long long)done, response.TotalMS,
             response.Redirects);
    if (!response.Ok())
        return Problem::Download;
    const std::string sum = HashText(hash);
    if (done != Wanted.FileSize || sum != Wanted.FileSha256)
    {
        LogPrint("update: SHA-256 %s, should be %s\n", sum.c_str(), Wanted.FileSha256.c_str());
        return Problem::WrongFile;
    }
    return Problem::None;
}

Updater::Problem Updater::Write(const std::string& path, const u8* data)
{
    const u64 size = Wanted.FileSize, start = TimeUS();
    int file = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (file < 0)
    {
        LogPrint("update: cannot create %s (%s)\n", path.c_str(), strerror(errno));
        return Problem::Card;
    }
    bool ok = true;
    for (u64 done = 0; ok && done < size && !Quit();)
    {
        const size_t piece = (size_t)std::min<u64>(kPiece, size - done);
        ok = WriteAll(file, data + done, piece);
        done += piece;
        Progress = kDownloadPart + kWritePart * done / size;
    }
    const int error = errno;
    fsync(file); // its result does not matter: the file is read back
    ok = close(file) == 0 && ok;
    if (Quit())
        return Problem::Card;
    if (!ok || SizeOf(path) != (long long)size)
    {
        LogPrint("update: cannot write %s (%s)\n", path.c_str(), strerror(error));
        return Problem::Card;
    }

    const u64 written = TimeUS();
    file = open(path.c_str(), O_RDONLY);
    const std::unique_ptr<u8[]> piece(new (std::nothrow) u8[kPiece]);
    ok = file >= 0 && piece;
    for (u64 done = 0; ok && done < size && !Quit();)
    {
        const size_t length = (size_t)std::min<u64>(kPiece, size - done);
        ok = ReadAll(file, piece.get(), length) && memcmp(piece.get(), data + done, length) == 0;
        done += length;
        Progress = kDownloadPart + kWritePart + (1 - kDownloadPart - kWritePart) * done / size;
    }
    if (file >= 0)
        close(file);
    LogPrint("update: written in %.0f ms, read back in %.0f ms: %s\n", (written - start) / 1000.0,
             (TimeUS() - written) / 1000.0, ok ? "the same" : "NOT THE SAME");
    return ok ? Problem::None : Problem::Card;
}

Updater::Problem Updater::Replace(const std::string& fresh)
{
    // A name of its own: the player may keep an .old.nro.
    const std::string stem = Own.substr(0, Own.size() - 4);
    Record record {Own, stem + ".old.nro", Wanted.Version};
    for (int i = 2; SizeOf(record.Old) >= 0; i++)
    {
        if (i > 20)
            return Problem::Card;
        record.Old = stem + ".old" + std::to_string(i) + ".nro";
    }

    // From here on Recover() can tell what there is.
    const u64 start = TimeUS();
    if (!WriteRecord(record))
    {
        LogPrint("update: cannot write %s (%s)\n", kRecordName, strerror(errno));
        RemoveRecord();
        return Problem::Card;
    }
    if (rename(Own.c_str(), record.Old.c_str()) != 0)
    {
        LogPrint("update: cannot move %s aside (%s)\n", Own.c_str(), strerror(errno));
        RemoveRecord();
        return Problem::Card;
    }
    if (rename(fresh.c_str(), Own.c_str()) != 0)
    {
        LogPrint("update: cannot move the new version into place (%s)\n", strerror(errno));
        if (rename(record.Old.c_str(), Own.c_str()) == 0)
            RemoveRecord();
        else // the old one can be started, and then puts itself back
            LogPrint("update: nor the old one back (%s): it is %s\n", strerror(errno), record.Old.c_str());
        return Problem::Card;
    }
    LogPrint("update: in place in %.1f ms, the version before is %s\n", (TimeUS() - start) / 1000.0,
             record.Old.c_str());
    Progress = 1;
    return Problem::None;
}

}
