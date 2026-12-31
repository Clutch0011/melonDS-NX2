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

#ifndef SWITCH2_USERINFO_H
#define SWITCH2_USERINFO_H

#include <array>
#include <string>
#include <vector>

#include <switch/types.h>

namespace melonDS { class Firmware; }

namespace Switch2
{

// What a DS knows of its user, which its own menu sets and games read:
// Settings > Emulation > DS user information. What is left open here stays as
// the firmware has it.
struct UserInfo
{
    int Language = -1;        // Firmware::Language, and 7 for Korean
    int BuiltInLanguage = -1; // when Language is open and the firmware is the built-in one, which only has English
    int Color = -1;           // 0 to 15
    int Month = 0, Day = 0;
    std::string Name, Message; // UTF-8
};
constexpr int kUserNameLength = 10;    // UTF-16 units
constexpr int kUserMessageLength = 26;

// As the DS keeps text: at most this many units and no half of a character,
// without control characters.
std::u16string UserText(const std::string& utf8, int most);

// The days of a month (29 in February).
int DaysOfMonth(int month);

// Puts it into a firmware, before a console is made with it. False if there
// was nothing to put in.
bool ApplyUserInfo(melonDS::Firmware& firmware, const UserInfo& user, bool builtIn);

// A firmware file is written back whole when a game or the DS menu changes
// something in it (Emulator::OnFirmwareWrite). What ApplyUserInfo put in must
// not come along, nor this Switch's MAC address: they are for the running
// console only.
class OwnFirmwareData
{
public:
    // As it was read, and once the console with it has been reset.
    explicit OwnFirmwareData(const melonDS::Firmware& file);
    void Given(const melonDS::Firmware& firmware);
    // The firmware as it goes into the file: with the user data and the MAC
    // address the file had, unless they were changed in the DS since, and
    // always as the console the file is of.
    std::vector<u8> ForFile(const melonDS::Firmware& firmware) const;

private:
    std::vector<u8> Own, Now;
    std::array<u8, 6> OwnMac {}, NowMac {};
    u16 OwnMacChecksum = 0; // WifiConfigChecksum
    u8 OwnType = 0;
};

}

#endif
