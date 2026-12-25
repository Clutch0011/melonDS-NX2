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

#include "GbaAuto.h"

#include <string.h>

#include "Config.h"
#include "Lang.h"

namespace Switch2
{

namespace
{

struct AutoAddon
{
    // The start of the game code: three letters for a game's releases in
    // all regions, four for one release.
    char Code[5];
    GbaSlotChoice Addon;
};

// The first entry that matches counts, so exceptions come first.
//
// The Rumble Pak's games are those of Nintendo's Japanese list
// (nintendo.co.jp/ds/shindou, releases to June 2008), Morden's list
// (NDSRumbleList.txt, September 2009), Wikipedia's "List of Nintendo DS
// accessories", KrK's list (ne.jp/asahi/krk/kct/misc/rumble.htm),
// libretro-database's metadat/rumble and GameTDB; the codes are No-Intro's
// and GameTDB's. A game listed wrongly just leaves the pak alone. Releases
// in Korea are left out by AutoGbaAddon.
//
// Not here, to be chosen by hand: the solar sensors (Lunar Knights takes any
// of the three, each with another effect), the Guitar Grip for Band Hero
// (which may not need it), the Motion Pak that some homebrew reads, and GBA
// games.
constexpr AutoAddon kAutoAddons[] = {
    {"AOSJ", kGbaNone},   // Osu! Tatakae! Ouendan, which shares Elite Beat Agents' code
    {"CLJJ", kGbaRumble}, // Mario & Luigi RPG 3 (Bowser's Inside Story): in Japan only

    {"UBR", kGbaExpansion}, // Nintendo DS Browser, which does not run without it

    // Tony Hawk's Motion, which does not start without it, in all its regions.
    // Not by three letters: CTWJ is The Tower DS.
    {"CTWE", kGbaMotion},
    {"CTWP", kGbaMotion},

    // These do not play without it.
    {"YGH", kGbaGuitar}, // Guitar Hero: On Tour
    {"Y5R", kGbaGuitar}, // Guitar Hero: On Tour (demo)
    {"CGS", kGbaGuitar}, // Guitar Hero: On Tour - Decades
    {"Y56", kGbaGuitar}, // Guitar Hero: On Tour - Decades (demo)
    {"C6Q", kGbaGuitar}, // Guitar Hero: On Tour - Modern Hits
    {"Y6R", kGbaGuitar}, // Guitar Hero: On Tour - Modern Hits (demo)

    {"A3W", kGbaRumble}, // Race Driver: Create & Race, V8 Supercars Australia 3
    {"A54", kGbaRumble}, // Super Princess Peach (demo)
    {"A58", kGbaRumble}, // Mario & Luigi: Partners in Time (demo)
    {"A5Q", kGbaRumble}, // Boku wa Koukuu Kanseikan DS (Air Traffic Chaos)
    {"A6S", kGbaRumble}, // The Legend of Spyro: A New Beginning
    {"A76", kGbaRumble}, // Metroid Prime Hunters (demo)
    {"AC5", kGbaRumble}, // Mahjong Fight Club DS: Wi-Fi Taiou
    {"ACL", kGbaRumble}, // Custom Robo Arena
    {"AGD", kGbaRumble}, // Treasure Gaust: Gaust Diver Deep Blue
    {"AMH", kGbaRumble}, // Metroid Prime Hunters
    {"AO2", kGbaRumble}, // Moero! Nekketsu Rhythm Damashii: Osu! Tatakae! Ouendan 2
    {"AOS", kGbaRumble}, // Elite Beat Agents
    {"AP2", kGbaRumble}, // Metroid Prime Pinball
    {"API", kGbaRumble}, // Power Pro Kun Pocket 9
    {"APL", kGbaRumble}, // Magnetica, Actionloop
    {"APU", kGbaRumble}, // Puyo Puyo! 15th Anniversary
    {"AQD", kGbaRumble}, // Treasure Gaust: Gaust Diver Crimson Red
    {"ARM", kGbaRumble}, // Mario & Luigi: Partners in Time
    {"ASF", kGbaRumble}, // Star Fox Command
    {"ASP", kGbaRumble}, // Super Princess Peach
    {"ATD", kGbaRumble}, // Clubhouse Games, 42 All-Time Classics
    {"ATG", kGbaRumble}, // Daredemo Asobi Taizen
    {"ATJ", kGbaRumble}, // Star Trek: Tactical Assault
    {"AV8", kGbaRumble}, // Professional Fisherman's Tour: Northern Hemisphere
    {"AVX", kGbaRumble}, // Corvette Evolution GT
    {"AW8", kGbaRumble}, // WWE SmackDown vs. Raw 2008
    {"AWA", kGbaRumble}, // Wario: Master of Disguise
    {"AWD", kGbaRumble}, // Diddy Kong Racing DS
    {"AWI", kGbaRumble}, // Hotel Dusk: Room 215
    {"AWW", kGbaRumble}, // The Wild West
    {"AXB", kGbaRumble}, // Daigassou! Band Brothers DX
    {"AXI", kGbaRumble}, // Theta
    {"AXP", kGbaRumble}, // Picross DS
    {"BGE", kGbaRumble}, // Planet 51: The Game
    {"BHF", kGbaRumble}, // Higurashi no Naku Koro ni Kizuna IV
    {"BID", kGbaRumble}, // Akai Ito Destiny DS
    {"BNN", kGbaRumble}, // Need for Speed: Nitro
    {"BT2", kGbaRumble}, // TrackMania Turbo
    {"C69", kGbaRumble}, // Colin McRae: DiRT 2
    {"CAB", kGbaRumble}, // Animal Boxing
    {"CAO", kGbaRumble}, // Air Traffic Chaos
    {"CH7", kGbaRumble}, // Higurashi no Naku Koro ni Kizuna II
    {"CHG", kGbaRumble}, // Higurashi no Naku Koro ni Kizuna I
    {"CHI", kGbaRumble}, // Higurashi no Naku Koro ni Kizuna III
    {"CIA", kGbaRumble}, // Akai Ito DS
    {"CJ6", kGbaRumble}, // Akagawa Jirou Mystery: Tsuki no Hikari
    {"CND", kGbaRumble}, // Need for Speed: Undercover
    {"COO", kGbaRumble}, // Moon
    {"CP3", kGbaRumble}, // Viva Pinata: Pocket Paradise
    {"CS3", kGbaRumble}, // Sonic & SEGA All-Stars Racing
    {"CTR", kGbaRumble}, // TrackMania DS
    {"CV8", kGbaRumble}, // Space Invaders Extreme 2
    {"UXB", kGbaRumble}, // Jam with the Band
    {"VHW", kGbaRumble}, // Hot Wheels: Track Attack
    {"YBA", kGbaRumble}, // Bomberman 2
    {"YDU", kGbaRumble}, // Bakusou Dekotora Densetsu Black
    {"YFR", kGbaRumble}, // Ferrari Challenge: Trofeo Pirelli
    {"YG6", kGbaRumble}, // Race Driver: GRID
    {"YIM", kGbaRumble}, // Iron Man
    {"YJ2", kGbaRumble}, // Juiced 2: Hot Import Nights
    {"YKB", kGbaRumble}, // Tank Beat 2, Heavy Armor Brigade
    {"YKR", kGbaRumble}, // Culdcept DS
    {"YLU", kGbaRumble}, // Last Window: The Secret of Cape West
    {"YOE", kGbaRumble}, // Orcs & Elves
    {"YOQ", kGbaRumble}, // Akagawa Jirou Mystery: Yasoukyoku
    {"YPJ", kGbaRumble}, // Power Pro Kun Pocket 10
    {"YT7", kGbaRumble}, // SEGA Superstars Tennis
    {"YX8", kGbaRumble}, // Tomb Raider: Underworld
    {"YXX", kGbaRumble}, // Space Invaders Extreme
};

}

int AutoGbaAddon(const std::string& gameKey)
{
    // Config::GameKey gives games without a proper code "file:" and a name.
    if (gameKey.compare(0, 5, "game:") != 0)
        return kGbaNone;
    const char* code = gameKey.c_str() + 5;
    for (const AutoAddon& a : kAutoAddons)
        if (!strncmp(code, a.Code, strlen(a.Code)))
        {
            // The pak was never sold in Korea, and the games released there
            // had its support taken out (seen in the code of four: Elite
            // Beat Agents, Hotel Dusk, Metroid Prime Hunters and Mario &
            // Luigi: Partners in Time never start the motor). No such rule
            // is known for other regions; iQue's six games for China are
            // none of these.
            if (a.Addon == kGbaRumble && code[3] == 'K')
                return kGbaNone;
            return a.Addon;
        }
    return kGbaNone;
}

std::string GbaSlotLabel(int value, const std::string& gameKey)
{
    const SettingDef& d = Setting(SettingId::GbaSlot);
    if (gameKey.empty() && value == kGbaNone)
        return T("Off");
    if (value != kGbaAuto || gameKey.empty())
        return d.Label(value);
    return TF("Auto (%s)", d.Label(AutoGbaAddon(gameKey)).c_str());
}

}
