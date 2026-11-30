/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef BOARDDOWNLOADERCOMMON_HPP
#define BOARDDOWNLOADERCOMMON_HPP

#include <QColor>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QString>
#include <cstdint>
#include <QUrl>
#include <QWidget>

#include <RMG-Core/RomHeader.hpp>
#include <RMG-Core/RomSettings.hpp>

#include <optional>

namespace UserInterface
{
namespace Dialog
{

enum class MarioPartyTarget
{
    Unknown = 0,
    MarioParty1,
    MarioParty2,
    MarioParty3,
};

enum class BoardCatalogSort
{
    LastUpdated = 1,
    ReleaseDate = 2,
    Rating = 3,
    Alphabetical = 4,
    Downloads = 5,
};

enum class BoardCatalogDirection
{
    Descending = 1,
    Ascending = 2,
};

struct MarioPartyRomMatch
{
    QString path;
    QString goodName;
    int qualityScore = 0;
};

struct PartyPlannerCliInfo
{
    QString path;
    bool usesWine = false;
};

QString boardDownloaderApiBaseUrl(void);
QUrl projectIconUrl(int projectId);

constexpr inline int boardDownloaderDefaultPageSize(void)
{
    return 50;
}

std::optional<PartyPlannerCliInfo> resolvePartyPlannerCli(void);

bool isMarioParty1(const CoreRomHeader& header, const CoreRomSettings& settings);
bool isMarioParty2(const CoreRomHeader& header, const CoreRomSettings& settings);
bool isMarioParty3(const CoreRomHeader& header, const CoreRomSettings& settings);

MarioPartyTarget marioPartyTargetForRom(const CoreRomHeader& header, const CoreRomSettings& settings);
MarioPartyTarget marioPartyTargetFromGameId(int gameId);
int gameIdFromJson(const QJsonObject& object);
int gameIdFromBoardFilePrefix(const QByteArray& prefix);
int resolveProjectGameId(int projectId);

int goodNameQualityScore(const QString& goodName);
QString marioPartyTargetLabel(MarioPartyTarget target);

std::optional<MarioPartyRomMatch> findBestMarioPartyRom(MarioPartyTarget target);
QString formatBoardDate(const QString& date);
qint64 boardDateSortKey(const QString& date);
QString formatBoardRating(int rating);
QString formatBoardDescription(const QString& text);
QColor boardUiAccentColor(const QWidget* widget);
void applyBoardDownloaderRequest(QNetworkRequest& request);

QString sanitizeBoardFileName(const QString& fileName);
bool patchMarioPartyBoardRom(QWidget* parent,
                             const QString& boardFilePath,
                             const QString& romFilePath,
                             const QString& outputFilePath);

} // namespace Dialog
} // namespace UserInterface

#endif // BOARDDOWNLOADERCOMMON_HPP
