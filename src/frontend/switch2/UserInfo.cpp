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

#include "UserInfo.h"

#include <algorithm>
#include <string.h>

#include "SPI_Firmware.h"

namespace Switch2
{

using melonDS::Firmware;

// Firmware::Language calls it Reserved, and has no such console.
constexpr int kKorean = 7;
constexpr u8 kKoreanDSLite = 0x35;

std::u16string UserText(const std::string& utf8, int most)
{
    std::u16string out;
    for (size_t i = 0; i < utf8.size();)
    {
        const u8 lead = (u8)utf8[i];
        const int length = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 0;
        if (!length || i + length > utf8.size())
        {
            i++; // not UTF-8
            continue;
        }
        u32 c = length == 1 ? lead : lead & (0x7F >> length);
        bool good = true;
        for (int k = 1; k < length; k++)
        {
            good = good && ((u8)utf8[i + k] & 0xC0) == 0x80;
            c = c << 6 | ((u8)utf8[i + k] & 0x3F);
        }
        i += good ? length : 1;
        if (!good || c < 0x20 || c == 0x7F || c > 0x10FFFF || (c >= 0xD800 && c < 0xE000))
            continue;
        if ((int)out.size() + (c > 0xFFFF ? 2 : 1) > most)
            break;
        if (c > 0xFFFF)
        {
            out += (char16_t)(0xD800 + ((c - 0x10000) >> 10));
            out += (char16_t)(0xDC00 + ((c - 0x10000) & 0x3FF));
        }
        else
            out += (char16_t)c;
    }
    return out;
}

int DaysOfMonth(int month)
{
    static const int kDays[12] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month >= 1 && month <= 12 ? kDays[month - 1] : 0;
}

bool ApplyUserInfo(Firmware& firmware, const UserInfo& user, bool builtIn)
{
    const int language = user.Language >= 0 ? user.Language : builtIn ? user.BuiltInLanguage : -1;
    const std::u16string name = UserText(user.Name, kUserNameLength);
    const std::u16string message = UserText(user.Message, kUserMessageLength);
    const bool birthday = user.Day >= 1 && user.Day <= DaysOfMonth(user.Month);
    if (language < 0 && user.Color < 0 && !birthday && name.empty() && message.empty())
        return false;

    Firmware::UserData data = firmware.GetEffectiveUserData();
    if (language >= 0)
    {
        // Chinese and Korean came later, in a part of the user data that only
        // the consoles sold with them have; the language of the first part is
        // English there, for the games that do not know the other. The iQue DS
        // as in the Qt frontend, the Korean DS Lite as in a real one's dump.
        const bool extended = language >= Firmware::Language::Chinese;
        const bool korean = language == kKorean;
        if (extended && data.ExtendedSettings.Unknown0 != 0x01)
        {
            u8& type = firmware.GetHeader().ConsoleType;
            type = korean ? kKoreanDSLite : type == Firmware::FirmwareConsoleType::DS ? 0x43 : type | 0x43;
            data.ExtendedSettings.Unknown0 = 0x01;
            data.ExtendedSettings.SupportedLanguageMask = korean ? 0xAF : 0x7F;
        }
        data.Settings = (u16)((data.Settings & ~7) | (extended ? (int)Firmware::Language::English : language));
        if (data.ExtendedSettings.Unknown0 == 0x01)
        {
            data.ExtendedSettings.ExtendedLanguage = (Firmware::Language)language;
            data.ExtendedSettings.SupportedLanguageMask |= 1 << language;
        }
    }
    if (user.Color >= 0)
        data.FavoriteColor = (u8)(user.Color & 15);
    if (birthday)
    {
        data.BirthdayMonth = (u8)user.Month;
        data.BirthdayDay = (u8)user.Day;
    }
    if (!name.empty())
    {
        memset(data.Nickname, 0, sizeof(data.Nickname));
        std::copy(name.begin(), name.end(), data.Nickname);
        data.NameLength = (u16)name.size();
    }
    if (!message.empty())
    {
        memset(data.Message, 0, sizeof(data.Message));
        std::copy(message.begin(), message.end(), data.Message);
        data.MessageLength = (u16)message.size();
    }
    data.UpdateChecksum();
    // The firmware has two copies, of which the newer one counts. Both, as
    // FirmwareMem::Reset gives a copy that was not valid a valid checksum.
    for (Firmware::UserData& copy : firmware.GetUserData())
        copy = data;
    return true;
}

static std::vector<u8> UserDataOf(const Firmware& firmware)
{
    const u8* data = firmware.GetUserDataPosition();
    return std::vector<u8>(data, data + 2 * sizeof(Firmware::UserData));
}

OwnFirmwareData::OwnFirmwareData(const Firmware& file)
    : Own(UserDataOf(file)), OwnMac(file.GetHeader().MacAddr), OwnMacChecksum(file.GetHeader().WifiConfigChecksum),
      OwnType(file.GetHeader().ConsoleType)
{
}

void OwnFirmwareData::Given(const Firmware& firmware)
{
    Now = UserDataOf(firmware);
    NowMac = firmware.GetHeader().MacAddr;
}

std::vector<u8> OwnFirmwareData::ForFile(const Firmware& firmware) const
{
    std::vector<u8> file(firmware.Buffer(), firmware.Buffer() + firmware.Length());
    if (UserDataOf(firmware) == Now)
        std::copy(Own.begin(), Own.end(), &file[firmware.GetUserDataOffset()]);
    // The file's own in any case: the DS menu changes the user data, never
    // which console it is, and ApplyUserInfo may have made it another one.
    auto& header = *reinterpret_cast<Firmware::FirmwareHeader*>(file.data());
    header.ConsoleType = OwnType;
    if (header.MacAddr == NowMac)
    {
        header.MacAddr = OwnMac;
        header.WifiConfigChecksum = OwnMacChecksum;
    }
    return file;
}

}
