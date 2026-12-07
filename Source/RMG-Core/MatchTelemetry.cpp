/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#define CORE_INTERNAL

#include "MatchTelemetry.hpp"
#include "Library.hpp"
#include "MPNMemory.h"
#include "m64p/Api.hpp"

#include <cstring>
#include <mutex>

namespace
{
enum class PartyGame
{
    None,
    MP1,
    MP2,
    MP3
};

static bool l_RomCached = false;
static CoreRomHeader l_Header;
static CoreRomSettings l_Settings;
static CoreMatchTelemetrySnapshot l_Snapshot;
static std::mutex l_Mutex;
static int l_ResultsScene = -1;
static int l_ResultsFrames = 0;

static bool contains_title(const std::string& haystack, const char* needle)
{
    return haystack.find(needle) != std::string::npos;
}

static bool is_mario_party_1(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    return contains_title(settings.GoodName, "MarioParty") ||
           contains_title(settings.GoodName, "Mario Party") ||
           contains_title(settings.InternalName, "MARIO PARTY") ||
           header.GameID == "CLBE";
}

static bool is_mario_party_2(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    return contains_title(settings.GoodName, "MarioParty2") ||
           contains_title(settings.GoodName, "Mario Party 2") ||
           contains_title(settings.InternalName, "MARIO PARTY 2") ||
           header.GameID == "NMWE";
}

static bool is_mario_party_3(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    return header.GameID == "NMVE" ||
           contains_title(settings.GoodName, "MarioParty3") ||
           contains_title(settings.GoodName, "Mario Party 3") ||
           contains_title(settings.InternalName, "MARIO PARTY 3");
}

static PartyGame party_game(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    if (is_mario_party_3(header, settings))
    {
        return PartyGame::MP3;
    }
    if (is_mario_party_2(header, settings))
    {
        return PartyGame::MP2;
    }
    if (is_mario_party_1(header, settings))
    {
        return PartyGame::MP1;
    }
    return PartyGame::None;
}

static const uint8_t* rdram_bytes(void)
{
    if (m64p::Core.DebugMemGetPointer == nullptr)
    {
        return nullptr;
    }
    return static_cast<const uint8_t*>(m64p::Core.DebugMemGetPointer(M64P_DBG_PTR_RDRAM));
}

// mupen stores each RDRAM word as a host uint32. Byte 0 of that word is the
// high byte of the N64 address, which is what the existing turn-count reads use.
static uint8_t read_u8(const uint8_t* rdram, uint32_t n64Offset)
{
    if (rdram == nullptr || n64Offset >= 0x7FFFFC)
    {
        return 0;
    }

    uint32_t word = 0;
    std::memcpy(&word, rdram + (n64Offset & ~3u), sizeof(word));
    const unsigned shift = 24u - 8u * (n64Offset & 3u);
    return static_cast<uint8_t>((word >> shift) & 0xFFu);
}

static int16_t read_s16(const uint8_t* rdram, uint32_t n64Offset)
{
    const int value = (static_cast<int>(read_u8(rdram, n64Offset)) << 8) |
                      static_cast<int>(read_u8(rdram, n64Offset + 1));
    return static_cast<int16_t>(value);
}

static uint32_t read_u32(const uint8_t* rdram, uint32_t n64Offset)
{
    return (static_cast<uint32_t>(read_u8(rdram, n64Offset)) << 24) |
           (static_cast<uint32_t>(read_u8(rdram, n64Offset + 1)) << 16) |
           (static_cast<uint32_t>(read_u8(rdram, n64Offset + 2)) << 8) |
           static_cast<uint32_t>(read_u8(rdram, n64Offset + 3));
}

static std::string character_name(int id, int count)
{
    if (id < 0 || id >= count || id >= static_cast<int>(sizeof(MP_CHARACTERS) / sizeof(MP_CHARACTERS[0])))
    {
        return {};
    }
    return MP_CHARACTERS[id];
}

static void add_bonus(CoreMatchTelemetrySnapshot& snapshot, const char* kind, const int stats[4],
                      const int slots[4], const bool active[4])
{
    if (snapshot.bonusCount >= 4)
    {
        return;
    }

    int best = 0;
    bool any = false;
    for (int i = 0; i < 4; ++i)
    {
        if (!active[i])
        {
            continue;
        }
        if (!any || stats[i] > best)
        {
            best = stats[i];
            any = true;
        }
    }
    if (!any)
    {
        return;
    }

    CoreMatchBonusStar& bonus = snapshot.bonuses[snapshot.bonusCount++];
    bonus.kind = kind;
    bonus.statValue = best;
    bonus.winnerCount = 0;
    for (int i = 0; i < 4; ++i)
    {
        if (active[i] && stats[i] == best && bonus.winnerCount < 4)
        {
            bonus.winnerSlots[bonus.winnerCount++] = slots[i];
        }
    }
}

// MP2 and MP3 keep the live overlay id in the scene word. MP1 keeps it on the
// overlay history stack. The save data file select copies in does not change it.
static int live_overlay(PartyGame game, const uint8_t* rdram, uint32_t scene)
{
    if (game != PartyGame::MP1)
    {
        return static_cast<int>(scene);
    }

    const int index = read_s16(rdram, 0x0C597Eu);
    if (index < 0 || index > 11)
    {
        return -1;
    }
    return static_cast<int>(read_u32(rdram, 0x0F37F8u + static_cast<uint32_t>(index) * 8u));
}

// File select copies the save into RAM before the board overlay is running.
static bool board_overlay_visible(PartyGame game, int overlay)
{
    if (game == PartyGame::MP1)
    {
        return overlay >= 0x36 && overlay <= 0x3E;
    }
    if (game == PartyGame::MP2)
    {
        return (overlay >= 0x43 && overlay <= 0x48) || overlay == 0x4D;
    }
    return (overlay >= 72 && overlay <= 78) || overlay == 83 ||
           (overlay >= 91 && overlay <= 97) || overlay == 100;
}

// 0x6F and 0x70 are also the coin screen the board opens after every minigame.
// That call leaves the board overlay underneath. The party only returns to
// them, with the board gone, once the board itself has exited.
static bool mp2_party_has_exited(const uint8_t* rdram)
{
    const int index = read_s16(rdram, 0x0CD418u);
    if (index <= 0 || index > 11)
    {
        return index == 0;
    }

    const int previous = static_cast<int>(read_u32(rdram, 0x0FDBE8u + static_cast<uint32_t>(index - 1) * 8u));
    const bool boardUnderneath = (previous >= 0x43 && previous <= 0x48) || previous == 0x4D;
    return !boardUnderneath;
}

// The standings at the end of the party. The coin screen after a minigame
// must not end the match or supply the image.
static bool is_final_results(PartyGame game, const uint8_t* rdram, int overlay)
{
    switch (game)
    {
    case PartyGame::MP1:
        return overlay == 0x40 || overlay == 0x64;
    case PartyGame::MP2:
        return (overlay == 0x6F || overlay == 0x70) && mp2_party_has_exited(rdram);
    case PartyGame::MP3:
        return overlay == 79 || overlay == 85 || overlay == 98 || overlay == 99;
    default:
        return false;
    }
}

static void read_players(const uint8_t* rdram, PartyGame game, CoreMatchTelemetrySnapshot& snapshot)
{
    const uint32_t base = game == PartyGame::MP1 ? 0x0F32B0u : game == PartyGame::MP2 ? 0x0FD2C0u : 0x0D1108u;
    const uint32_t stride = game == PartyGame::MP1 ? 0x30u : game == PartyGame::MP2 ? 0x34u : 0x38u;
    const int characterCount = game == PartyGame::MP3 ? 8 : 6;

    // The opening dice roll reorders GwPlayer into turn order. The controller
    // port is copied with the record, so it still matches the lobby slot.
    int ports[4];
    int portCount[4] = {};
    for (int i = 0; i < 4; ++i)
    {
        const uint32_t player = base + static_cast<uint32_t>(i) * stride;
        const uint32_t portOffset = game == PartyGame::MP3 ? 0x02u : 0x03u;
        const int port = static_cast<int>(read_u8(rdram, player + portOffset));
        ports[i] = port;
        if (port >= 0 && port < 4)
        {
            ++portCount[port];
        }
    }

    int bonusStats[3][4] = {};
    int slots[4] = {};
    bool active[4] = {};

    for (int i = 0; i < 4; ++i)
    {
        const uint32_t player = base + static_cast<uint32_t>(i) * stride;
        int character = 0;
        int coins = 0;
        int stars = 0;
        int space = -1;
        bool isCom = false;

        if (game == PartyGame::MP1)
        {
            character = static_cast<int>(read_u8(rdram, player + 0x04));
            coins = read_s16(rdram, player + 0x08);
            stars = read_s16(rdram, player + 0x0C);
            space = static_cast<int>(static_cast<uint16_t>(read_s16(rdram, player + 0x10)));
            isCom = (static_cast<unsigned>(read_s16(rdram, player + 0x06)) & 1u) != 0;
            bonusStats[0][i] = read_s16(rdram, player + 0x24);
            bonusStats[1][i] = read_s16(rdram, player + 0x26);
            bonusStats[2][i] = static_cast<int>(read_u8(rdram, player + 0x28));
        }
        else if (game == PartyGame::MP2)
        {
            character = static_cast<int>(read_u8(rdram, player + 0x04));
            coins = read_s16(rdram, player + 0x08);
            stars = read_s16(rdram, player + 0x0E);
            space = read_s16(rdram, player + 0x12);
            isCom = (static_cast<unsigned>(read_s16(rdram, player + 0x06)) & 1u) != 0;
            bonusStats[0][i] = read_s16(rdram, player + 0x28);
            bonusStats[1][i] = read_s16(rdram, player + 0x2A);
            bonusStats[2][i] = static_cast<int>(read_u8(rdram, player + 0x2C));
        }
        else
        {
            character = static_cast<int>(read_u8(rdram, player + 0x03));
            coins = read_s16(rdram, player + 0x0A);
            stars = static_cast<int>(static_cast<int8_t>(read_u8(rdram, player + 0x0E)));
            space = static_cast<int>(static_cast<int8_t>(read_u8(rdram, player + 0x10)));
            isCom = (read_u8(rdram, player + 0x04) & 1u) != 0;
            bonusStats[0][i] = read_s16(rdram, player + 0x28);
            bonusStats[1][i] = read_s16(rdram, player + 0x2A);
            bonusStats[2][i] = static_cast<int>(static_cast<int8_t>(read_u8(rdram, player + 0x2C)));
        }

        if (character < 0 || character >= characterCount || coins < 0 || coins > 999 || stars < 0 || stars > 999)
        {
            continue;
        }

        const int slot = (ports[i] >= 0 && ports[i] < 4 && portCount[ports[i]] == 1) ? ports[i] + 1 : i + 1;
        CoreMatchTelemetryPlayer& out = snapshot.players[i];
        out.active = true;
        out.slot = slot;
        out.isCom = isCom;
        out.character = character_name(character, characterCount);
        out.stars = stars;
        out.coins = coins;
        if (space >= 0 && space <= 512)
        {
            out.space = "Space " + std::to_string(space);
        }
        slots[i] = slot;
        active[i] = true;
    }

    if (snapshot.onResultsScreen)
    {
        add_bonus(snapshot, "minigame", bonusStats[0], slots, active);
        add_bonus(snapshot, "coin", bonusStats[1], slots, active);
        add_bonus(snapshot, "happening", bonusStats[2], slots, active);
    }
}

static CoreMatchTelemetrySnapshot read_snapshot(void)
{
    CoreMatchTelemetrySnapshot snapshot;
    snapshot.gameId = l_Header.GameID;
    if (!l_Settings.GoodName.empty())
    {
        snapshot.gameTitle = l_Settings.GoodName;
    }
    else if (!l_Settings.InternalName.empty())
    {
        snapshot.gameTitle = l_Settings.InternalName;
    }
    else
    {
        snapshot.gameTitle = l_Header.Name;
    }

    const PartyGame game = party_game(l_Header, l_Settings);
    const uint8_t* rdram = rdram_bytes();
    if (game == PartyGame::None || rdram == nullptr)
    {
        l_ResultsScene = -1;
        l_ResultsFrames = 0;
        return snapshot;
    }

    uint8_t boardId = 0;
    uint8_t currentTurn = 0;
    uint8_t totalTurns = 0;
    uint32_t scene = 0;

    if (game == PartyGame::MP1)
    {
        boardId = read_u8(rdram, 0x0ED5C3);
        currentTurn = read_u8(rdram, 0x0ED5C9);
        totalTurns = read_u8(rdram, 0x0ED5C7);
        snapshot.valid = totalTurns > 0 && totalTurns <= 50 &&
                         currentTurn <= totalTurns && boardId != 10 &&
                         boardId < (sizeof(MP1_BOARDS) / sizeof(MP1_BOARDS[0]));
        if (boardId < (sizeof(MP1_BOARDS) / sizeof(MP1_BOARDS[0])))
        {
            snapshot.boardName = MP1_BOARDS[boardId];
        }
    }
    else if (game == PartyGame::MP2)
    {
        boardId = read_u8(rdram, 0x0F93AB);
        currentTurn = read_u8(rdram, 0x0F93B1);
        totalTurns = read_u8(rdram, 0x0F93AF);
        scene = read_u32(rdram, 0x0FA63C);
        snapshot.valid = totalTurns > 0 && boardId != 7 &&
                         boardId < (sizeof(MP2_BOARDS) / sizeof(MP2_BOARDS[0]));
        if (boardId < (sizeof(MP2_BOARDS) / sizeof(MP2_BOARDS[0])))
        {
            snapshot.boardName = MP2_BOARDS[boardId];
        }
    }
    else
    {
        boardId = read_u8(rdram, 0x0CD059);
        currentTurn = read_u8(rdram, 0x0CD05B);
        totalTurns = read_u8(rdram, 0x0CD05A);
        const uint8_t gameType = read_u8(rdram, 0x0CD058);
        scene = read_u32(rdram, 0x0CE200);
        // playMode is a bitmask: 1 party, 2 duel, 4 story.
        const bool story = (gameType & 0x04) != 0;
        const bool duel = (gameType & 0x02) != 0;
        snapshot.valid = !story && gameType >= 1 &&
                         gameType <= 6 && totalTurns > 0 &&
                         boardId < (sizeof(MP3_BOARDS) / sizeof(MP3_BOARDS[0]));
        if (boardId < (sizeof(MP3_BOARDS) / sizeof(MP3_BOARDS[0])))
        {
            snapshot.boardName = duel ? MP3_BOARDS_DUEL[boardId] : MP3_BOARDS[boardId];
        }
    }

    snapshot.currentTurn = currentTurn;
    snapshot.maxTurns = totalTurns;
    const int overlay = live_overlay(game, rdram, scene);
    snapshot.valid = snapshot.valid && board_overlay_visible(game, overlay);
    snapshot.onResultsScreen = is_final_results(game, rdram, overlay);
    snapshot.resultsScene = snapshot.onResultsScreen ? overlay : -1;
    if (snapshot.onResultsScreen)
    {
        if (l_ResultsScene != snapshot.resultsScene)
        {
            l_ResultsScene = snapshot.resultsScene;
            l_ResultsFrames = 0;
        }
        ++l_ResultsFrames;
    }
    else
    {
        l_ResultsScene = -1;
        l_ResultsFrames = 0;
    }
    snapshot.resultsFrames = l_ResultsFrames;

    if (snapshot.valid || snapshot.onResultsScreen)
    {
        read_players(rdram, game, snapshot);
    }
    else
    {
        snapshot.boardName.clear();
    }

    return snapshot;
}
} // namespace

CORE_EXPORT void CoreMatchTelemetrySetRom(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    std::lock_guard<std::mutex> lock(l_Mutex);
    l_Header = header;
    l_Settings = settings;
    l_RomCached = true;
    l_Snapshot = {};
    l_Snapshot.gameId = header.GameID;
    l_Snapshot.gameTitle = !settings.GoodName.empty() ? settings.GoodName : header.Name;
    l_ResultsScene = -1;
    l_ResultsFrames = 0;
}

CORE_EXPORT void CoreMatchTelemetryClearRom(void)
{
    std::lock_guard<std::mutex> lock(l_Mutex);
    l_RomCached = false;
    l_Snapshot = {};
    l_ResultsScene = -1;
    l_ResultsFrames = 0;
}

CORE_EXPORT void CoreMatchTelemetryUpdateFrame(void)
{
    if (!l_RomCached)
    {
        return;
    }

    CoreMatchTelemetrySnapshot snapshot = read_snapshot();
    std::lock_guard<std::mutex> lock(l_Mutex);
    l_Snapshot = std::move(snapshot);
}

CORE_EXPORT CoreMatchTelemetrySnapshot CoreMatchTelemetryGetSnapshot(void)
{
    std::lock_guard<std::mutex> lock(l_Mutex);
    return l_Snapshot;
}
