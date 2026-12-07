/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef CORE_MATCHTELEMETRY_HPP
#define CORE_MATCHTELEMETRY_HPP

#include "RomHeader.hpp"
#include "RomSettings.hpp"

#include <string>

struct CoreMatchTelemetryPlayer
{
    bool active = false;
    int slot = 0;
    bool isCom = false;
    std::string character;
    int stars = 0;
    int coins = 0;
    std::string space;
};

struct CoreMatchBonusStar
{
    std::string kind;
    int statValue = 0;
    int winnerSlots[4] = {};
    int winnerCount = 0;
};

struct CoreMatchTelemetrySnapshot
{
    bool valid = false;
    bool onResultsScreen = false;
    int resultsScene = -1;
    int resultsFrames = 0;
    std::string gameId;
    std::string gameTitle;
    std::string boardName;
    int currentTurn = 0;
    int maxTurns = 0;
    CoreMatchTelemetryPlayer players[4];
    int bonusCount = 0;
    CoreMatchBonusStar bonuses[4];
};

void CoreMatchTelemetrySetRom(const CoreRomHeader& header, const CoreRomSettings& settings);
void CoreMatchTelemetryClearRom(void);
void CoreMatchTelemetryUpdateFrame(void);
CoreMatchTelemetrySnapshot CoreMatchTelemetryGetSnapshot(void);

#endif // CORE_MATCHTELEMETRY_HPP
