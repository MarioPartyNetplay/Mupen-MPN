/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#include "BoardDownloaderCommon.hpp"
#include "Utilities/QtMessageBox.hpp"

#include <RMG-Core/Archive.hpp>
#include <RMG-Core/CachedRomHeaderAndSettings.hpp>
#include <RMG-Core/Directories.hpp>
#include <RMG-Core/Error.hpp>
#include <RMG-Core/Settings.hpp>

#include <QColor>
#include <QDate>
#include <QDir>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPalette>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <QtGlobal>

#include <algorithm>
#include <cstring>
#include <vector>

namespace UserInterface
{
namespace Dialog
{

namespace
{

QString lettersAndNumbersLower(const QString& value)
{
    QString normalized;
    normalized.reserve(value.size());
    for (const QChar character : value)
    {
        if (character.isLetterOrNumber())
        {
            normalized.append(character.toLower());
        }
    }
    return normalized;
}

bool containsTitle(const std::string& haystack, const char* needle)
{
    const QString normalizedHaystack = lettersAndNumbersLower(QString::fromStdString(haystack));
    const QString normalizedNeedle = lettersAndNumbersLower(QString::fromUtf8(needle));
    return !normalizedNeedle.isEmpty() && normalizedHaystack.contains(normalizedNeedle);
}

bool containsTitle(const QString& haystack, const char* needle)
{
    return containsTitle(haystack.toStdString(), needle);
}

bool romTextContains(const CoreRomHeader& header, const CoreRomSettings& settings, const char* needle)
{
    return containsTitle(settings.GoodName, needle) ||
           containsTitle(settings.InternalName, needle) ||
           containsTitle(header.Name, needle);
}

bool gameIdHasPrefix(const std::string& gameId, const char* prefix)
{
    return QString::fromStdString(gameId).startsWith(QString::fromUtf8(prefix), Qt::CaseInsensitive);
}

} // namespace

QString boardDownloaderApiBaseUrl(void)
{
    return QStringLiteral("https://ppapi.tabs.gay");
}

QUrl projectIconUrl(int projectId)
{
    return QUrl(boardDownloaderApiBaseUrl() + QStringLiteral("/project/%1/icon").arg(projectId));
}

std::optional<PartyPlannerCliInfo> resolvePartyPlannerCli(void)
{
    const QDir extrasDirectory(
        QDir(QString::fromStdString(CoreGetSharedDataDirectory().string())).filePath(QStringLiteral("pp64-cli")));

#if defined(Q_OS_WIN)
    const QStringList candidates = {QStringLiteral("partyplanner64-cli-win.exe")};
#elif defined(Q_OS_MACOS)
    const QStringList candidates = {
        QStringLiteral("partyplanner64-cli-macos"),
        QStringLiteral("partyplanner64-cli-linux"),
    };
#else
    const QStringList candidates = {QStringLiteral("partyplanner64-cli-linux")};
#endif

    for (const QString& candidate : candidates)
    {
        const QFileInfo cliInfo(extrasDirectory.filePath(candidate));
        if (!cliInfo.exists() || !cliInfo.isFile())
        {
            continue;
        }

        PartyPlannerCliInfo info;
        info.path = QDir::toNativeSeparators(cliInfo.absoluteFilePath());
#if defined(Q_OS_WIN)
        info.usesWine = false;
#else
        info.usesWine = candidate.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive);
#endif
        return info;
    }

    return std::nullopt;
}

bool isMarioParty3(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    return gameIdHasPrefix(header.GameID, "NMV") ||
           romTextContains(header, settings, "Mario Party 3") ||
           romTextContains(header, settings, "MarioParty3");
}

bool isMarioParty2(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    if (isMarioParty3(header, settings))
    {
        return false;
    }

    return gameIdHasPrefix(header.GameID, "NMW") ||
           romTextContains(header, settings, "Mario Party 2") ||
           romTextContains(header, settings, "MarioParty2");
}

bool isMarioParty1(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    if (isMarioParty3(header, settings) || isMarioParty2(header, settings))
    {
        return false;
    }

    return gameIdHasPrefix(header.GameID, "CLB") ||
           romTextContains(header, settings, "Mario Party") ||
           romTextContains(header, settings, "MarioParty");
}

MarioPartyTarget marioPartyTargetForRom(const CoreRomHeader& header, const CoreRomSettings& settings)
{
    if (isMarioParty3(header, settings))
    {
        return MarioPartyTarget::MarioParty3;
    }

    if (isMarioParty2(header, settings))
    {
        return MarioPartyTarget::MarioParty2;
    }

    if (isMarioParty1(header, settings))
    {
        return MarioPartyTarget::MarioParty1;
    }

    return MarioPartyTarget::Unknown;
}

MarioPartyTarget marioPartyTargetFromGameId(int gameId)
{
    switch (gameId)
    {
    case 1:
        return MarioPartyTarget::MarioParty1;
    case 2:
        return MarioPartyTarget::MarioParty2;
    case 3:
        return MarioPartyTarget::MarioParty3;
    default:
        return MarioPartyTarget::Unknown;
    }
}

int gameIdFromJson(const QJsonObject& object)
{
    const auto clampedGameId = [](int gameId) {
        return (gameId >= 1 && gameId <= 3) ? gameId : 0;
    };

    for (const QString& key : {QStringLiteral("gameId"), QStringLiteral("game_id"), QStringLiteral("game")})
    {
        const QJsonValue value = object.value(key);
        const int numeric = clampedGameId(value.toInt());
        if (numeric > 0)
        {
            return numeric;
        }

        const QString text = value.toString().trimmed().toLower();
        if (text.contains(QStringLiteral("party 3")) || text == QStringLiteral("mp3") || text == QStringLiteral("3"))
        {
            return 3;
        }
        if (text.contains(QStringLiteral("party 2")) || text == QStringLiteral("mp2") || text == QStringLiteral("2"))
        {
            return 2;
        }
        if (text.contains(QStringLiteral("party")) || text == QStringLiteral("mp1") || text == QStringLiteral("1"))
        {
            return 1;
        }
    }

    return 0;
}

int gameIdFromBoardFilePrefix(const QByteArray& prefix)
{
    const QString text = QString::fromUtf8(prefix.left(8192));
    const QRegularExpression gamePattern(QStringLiteral("\"game\"\\s*:\\s*([123])"));
    const QRegularExpressionMatch match = gamePattern.match(text);
    if (match.hasMatch())
    {
        return match.captured(1).toInt();
    }
    return 0;
}

QString formatBoardRating(int rating)
{
    if (rating <= 0)
    {
        return {};
    }

    const int clamped = qBound(1, rating, 5);
    QString stars;
    stars.reserve(5);
    for (int index = 0; index < 5; index++)
    {
        stars += QChar(index < clamped ? 0x2605 : 0x2606);
    }
    return QStringLiteral("%1  %2/5").arg(stars).arg(clamped);
}

QString formatBoardDescription(const QString& text)
{
    QString formatted = text.trimmed();
    if (formatted.isEmpty())
    {
        return formatted;
    }

    formatted.replace(QStringLiteral("Standard shop item"), QStringLiteral("\n• "));
    formatted.replace(QStringLiteral("Not sold in shops"), QStringLiteral(" (not in shops) "));
    formatted.replace(QStringLiteral("not sold in shops"), QStringLiteral(" (not in shops) "));
    formatted.replace(QRegularExpression(QStringLiteral("([A-Za-z])(\\d)")), QStringLiteral("\\1 \\2"));
    formatted.replace(QRegularExpression(QStringLiteral("coins(?=\\d)")), QStringLiteral("coins / "));
    formatted.replace(QRegularExpression(QStringLiteral(" {2,}")), QStringLiteral(" "));
    return formatted.trimmed();
}

void applyBoardDownloaderRequest(QNetworkRequest& request)
{
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) Mupen-MPN"));
}

namespace
{

QByteArray blockingNetworkGetPrefix(const QUrl& url, int maxBytes, QString& error)
{
    QNetworkAccessManager networkManager;
    QNetworkRequest request(url);
    applyBoardDownloaderRequest(request);

    QEventLoop loop;
    QNetworkReply* reply = networkManager.get(request);
    QByteArray data;
    QObject::connect(reply, &QNetworkReply::readyRead, [&]() {
        data += reply->readAll();
        if (gameIdFromBoardFilePrefix(data) > 0 || data.size() >= maxBytes)
        {
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();

    if (data.size() < maxBytes)
    {
        data += reply->readAll();
    }

    const bool canceled = reply->error() == QNetworkReply::OperationCanceledError;
    if (reply->error() != QNetworkReply::NoError && !canceled && data.isEmpty())
    {
        error = reply->errorString();
        reply->deleteLater();
        return {};
    }

    reply->deleteLater();
    return data.left(maxBytes);
}

QByteArray blockingNetworkGetAll(const QUrl& url, QString& error)
{
    QNetworkAccessManager networkManager;
    QNetworkRequest request(url);
    applyBoardDownloaderRequest(request);

    QEventLoop loop;
    QNetworkReply* reply = networkManager.get(request);
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    loop.exec();

    if (reply->error() != QNetworkReply::NoError)
    {
        error = reply->errorString();
        reply->deleteLater();
        return {};
    }

    const QByteArray data = reply->readAll();
    reply->deleteLater();
    return data;
}

} // namespace

int resolveProjectGameId(int projectId)
{
    if (projectId <= 0)
    {
        return 0;
    }

    QString error;
    const QByteArray filesData = blockingNetworkGetAll(
        QUrl(boardDownloaderApiBaseUrl() + QStringLiteral("/project/%1/files").arg(projectId)), error);
    if (filesData.isEmpty())
    {
        return 0;
    }

    const QJsonArray versions = QJsonDocument::fromJson(filesData).object().value(QStringLiteral("versions")).toArray();
    if (versions.isEmpty())
    {
        return 0;
    }

    QList<QJsonObject> sortedVersions;
    sortedVersions.reserve(versions.size());
    for (const QJsonValue& value : versions)
    {
        sortedVersions.push_back(value.toObject());
    }
    std::sort(sortedVersions.begin(), sortedVersions.end(), [](const QJsonObject& left, const QJsonObject& right) {
        return left.value(QStringLiteral("release_date")).toString() >
               right.value(QStringLiteral("release_date")).toString();
    });

    const QJsonObject latest = sortedVersions.first();
    QString downloadUrl = latest.value(QStringLiteral("download_link")).toString();
    if (downloadUrl.isEmpty())
    {
        return gameIdFromJson(latest);
    }

    const QByteArray prefix = blockingNetworkGetPrefix(QUrl(downloadUrl), 4096, error);
    const int fromBoard = gameIdFromBoardFilePrefix(prefix);
    if (fromBoard > 0)
    {
        return fromBoard;
    }

    return gameIdFromJson(latest);
}

int goodNameQualityScore(const QString& goodName)
{
    int score = 0;

    if (goodName.contains(QStringLiteral("[!]")))
    {
        score += 100;
    }

    if (goodName.contains(QStringLiteral("(U)")))
    {
        score += 10;
    }
    else if (goodName.contains(QStringLiteral("(E)")))
    {
        score += 8;
    }
    else if (goodName.contains(QStringLiteral("(J)")))
    {
        score += 6;
    }

    if (goodName.contains(QStringLiteral("[b")))
    {
        score -= 50;
    }

    if (goodName.contains(QStringLiteral("[f")))
    {
        score -= 30;
    }

    if (goodName.contains(QStringLiteral("[T")))
    {
        score -= 20;
    }

    if (goodName.contains(QStringLiteral("(unknown rom)")))
    {
        score -= 100;
    }

    return score;
}

QString marioPartyTargetLabel(MarioPartyTarget target)
{
    switch (target)
    {
    case MarioPartyTarget::MarioParty1:
        return QStringLiteral("Mario Party");
    case MarioPartyTarget::MarioParty2:
        return QStringLiteral("Mario Party 2");
    case MarioPartyTarget::MarioParty3:
        return QStringLiteral("Mario Party 3");
    default:
        return QStringLiteral("Unknown");
    }
}

std::optional<MarioPartyRomMatch> findBestMarioPartyRom(MarioPartyTarget target)
{
    if (target == MarioPartyTarget::Unknown)
    {
        return std::nullopt;
    }

    const QString directory = QString::fromStdString(CoreSettingsGetStringValue(SettingsID::RomBrowser_Directory));
    if (directory.isEmpty())
    {
        return std::nullopt;
    }

    const QStringList filters = {
        QStringLiteral("*.z64"),
        QStringLiteral("*.n64"),
        QStringLiteral("*.v64"),
        QStringLiteral("*.zip"),
        QStringLiteral("*.7z"),
    };

    QDirIterator iterator(directory, filters, QDir::Files, QDirIterator::Subdirectories);

    std::optional<MarioPartyRomMatch> bestMatch;

    while (iterator.hasNext())
    {
        const QString filePath = iterator.next();
        CoreRomType type;
        CoreRomHeader header;
        CoreRomSettings settings;
        MarioPartyTarget identified = MarioPartyTarget::Unknown;
        QString goodName;
        int qualityScore = 0;

        if (CoreGetCachedRomHeaderAndSettings(filePath.toStdU32String(), &type, &header, nullptr, &settings))
        {
            if (type != CoreRomType::Cartridge)
            {
                continue;
            }

            identified = marioPartyTargetForRom(header, settings);
            goodName = QString::fromStdString(settings.GoodName);
            qualityScore = goodNameQualityScore(goodName);
            if (header.CountryCode == static_cast<uint32_t>('E'))
            {
                qualityScore += 1000;
            }
        }

        if (identified == MarioPartyTarget::Unknown)
        {
            CoreRomHeader fileNameHeader;
            CoreRomSettings fileNameSettings;
            fileNameSettings.GoodName = QFileInfo(filePath).completeBaseName().toStdString();
            identified = marioPartyTargetForRom(fileNameHeader, fileNameSettings);
            if (goodName.isEmpty())
            {
                goodName = QString::fromStdString(fileNameSettings.GoodName);
            }
            qualityScore += goodNameQualityScore(goodName);
            qualityScore -= 25;
        }

        if (identified != target)
        {
            continue;
        }

        if (QFileInfo(filePath).suffix().compare(QStringLiteral("z64"), Qt::CaseInsensitive) == 0)
        {
            qualityScore += 5;
        }

        MarioPartyRomMatch match;
        match.path = filePath;
        match.goodName = goodName;
        match.qualityScore = qualityScore;

        if (!bestMatch.has_value() || match.qualityScore > bestMatch->qualityScore)
        {
            bestMatch = match;
        }
    }

    return bestMatch;
}

QString formatBoardDate(const QString& date)
{
    const QDate parsed = QDate::fromString(date, QStringLiteral("yyyy-MM-dd"));
    if (!parsed.isValid())
    {
        return date;
    }

    return parsed.toString(QStringLiteral("MMMM d, yyyy"));
}

qint64 boardDateSortKey(const QString& date)
{
    const QString trimmed = date.trimmed();
    if (trimmed.isEmpty())
    {
        return 0;
    }

    const QDate isoDate = QDate::fromString(trimmed.left(10), QStringLiteral("yyyy-MM-dd"));
    if (isoDate.isValid())
    {
        return isoDate.toJulianDay();
    }

    bool ok = false;
    const qint64 numeric = trimmed.toLongLong(&ok);
    if (ok)
    {
        return numeric;
    }

    return 0;
}

namespace
{

QString absoluteNativePath(const QString& path)
{
    return QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
}

bool ensureParentDirectoryExists(const QString& filePath, QString& error)
{
    const QFileInfo fileInfo(filePath);
    const QString directoryPath = fileInfo.absolutePath();
    if (directoryPath.isEmpty())
    {
        error = QStringLiteral("Invalid output path.");
        return false;
    }

    QDir directory(directoryPath);
    if (directory.exists())
    {
        return true;
    }

    if (!directory.mkpath(QStringLiteral(".")))
    {
        error = QStringLiteral("Could not create directory: %1").arg(directoryPath);
        return false;
    }

    return true;
}

bool replaceExistingFile(const QString& filePath, QString& error)
{
    if (!QFile::exists(filePath))
    {
        return true;
    }

    QFile existingFile(filePath);
    existingFile.setPermissions(existingFile.permissions() | QFile::WriteOwner | QFile::WriteUser | QFile::WriteGroup |
                                QFile::WriteOther);
    if (QFile::remove(filePath))
    {
        return true;
    }

    error = QStringLiteral("Could not overwrite existing file: %1").arg(filePath);
    return false;
}

struct PartyPlannerPatchResult
{
    bool success = false;
    bool canForce = false;
    QString output;
};

PartyPlannerPatchResult runPartyPlannerPatch(const PartyPlannerCliInfo& cli,
                                             const QString& boardFilePath,
                                             const QString& romFilePath,
                                             const QString& outputFilePath,
                                             bool force)
{
    PartyPlannerPatchResult result;

    QProcess process;
    QStringList arguments;
    arguments << QStringLiteral("overwrite")
              << QStringLiteral("--rom-file") << romFilePath
              << QStringLiteral("--target-board-index") << QStringLiteral("0")
              << QStringLiteral("--board-file") << boardFilePath
              << QStringLiteral("--output-file") << outputFilePath;
    if (force)
    {
        arguments << QStringLiteral("--force");
    }

    if (cli.usesWine)
    {
        process.setProgram(QStringLiteral("wine"));
        QStringList wineArguments;
        wineArguments << cli.path;
        wineArguments.append(arguments);
        process.setArguments(wineArguments);
    }
    else
    {
        process.setProgram(cli.path);
        process.setArguments(arguments);
        process.setWorkingDirectory(QFileInfo(cli.path).absolutePath());
    }

    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start();
    if (!process.waitForStarted())
    {
        result.output = process.errorString();
        return result;
    }

    if (!process.waitForFinished(-1))
    {
        result.output = QStringLiteral("PartyPlanner64 CLI timed out.");
        return result;
    }

    result.output = QString::fromUtf8(process.readAll()).trimmed();
    const QFileInfo outputInfo(outputFilePath);
    const bool wroteOutput =
        outputInfo.exists() && outputInfo.isFile() && outputInfo.size() > 0;
    const bool exitedCleanly =
        process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;

    result.canForce = result.output.contains(QStringLiteral("Use --force to overwrite anyway."));
    result.success = exitedCleanly && wroteOutput;
    return result;
}

QString partyPlannerPatchWarnings(const QString& cliOutput)
{
    QStringList warnings;
    for (const QString& line : cliOutput.split(QRegularExpression(QStringLiteral("[\\r\\n]+"))))
    {
        if (line.startsWith(QStringLiteral("Warning:")))
        {
            warnings.push_back(line.mid(QStringLiteral("Warning:").size()).trimmed());
        }
    }
    return warnings.join(QStringLiteral("\n"));
}

bool romMagicEquals(const QByteArray& bytes, unsigned char a, unsigned char b, unsigned char c, unsigned char d)
{
    return bytes.size() >= 4 &&
           static_cast<unsigned char>(bytes.at(0)) == a &&
           static_cast<unsigned char>(bytes.at(1)) == b &&
           static_cast<unsigned char>(bytes.at(2)) == c &&
           static_cast<unsigned char>(bytes.at(3)) == d;
}

void reverseByteGroups(QByteArray& bytes, int groupSize)
{
    for (int index = 0; index + groupSize <= bytes.size(); index += groupSize)
    {
        for (int offset = 0; offset < groupSize / 2; ++offset)
        {
            const char left = bytes.at(index + offset);
            bytes[index + offset] = bytes.at(index + groupSize - 1 - offset);
            bytes[index + groupSize - 1 - offset] = left;
        }
    }
}

bool readRomBytes(const QString& romFilePath, QByteArray& bytes, QString& error)
{
    const QString suffix = QFileInfo(romFilePath).suffix().toLower();
    if (suffix == QStringLiteral("zip") || suffix == QStringLiteral("7z"))
    {
        std::filesystem::path extractedName;
        bool isDisk = false;
        std::vector<char> buffer;
        const std::filesystem::path archivePath(romFilePath.toStdU32String());
        if (!CoreReadArchiveFile(archivePath, extractedName, isDisk, buffer) || isDisk || buffer.empty())
        {
            error = QStringLiteral("Could not read a cartridge ROM from %1").arg(romFilePath);
            const std::string coreError = CoreGetError();
            if (!coreError.empty())
            {
                error += QStringLiteral("\n%1").arg(QString::fromStdString(coreError));
            }
            return false;
        }

        bytes.resize(static_cast<int>(buffer.size()));
        std::memcpy(bytes.data(), buffer.data(), buffer.size());
        return true;
    }

    QFile romFile(romFilePath);
    if (!romFile.open(QIODevice::ReadOnly))
    {
        error = QStringLiteral("Could not read base ROM: %1").arg(romFilePath);
        return false;
    }

    bytes = romFile.readAll();
    if (bytes.isEmpty())
    {
        error = QStringLiteral("Base ROM is empty: %1").arg(romFilePath);
        return false;
    }

    return true;
}

bool normalizeRomToBigEndian(QByteArray& bytes, QString& error)
{
    if (romMagicEquals(bytes, 0x80, 0x37, 0x12, 0x40))
    {
        return true;
    }

    if (romMagicEquals(bytes, 0x37, 0x80, 0x40, 0x12))
    {
        reverseByteGroups(bytes, 2);
        return true;
    }

    if (romMagicEquals(bytes, 0x40, 0x12, 0x37, 0x80))
    {
        reverseByteGroups(bytes, 4);
        return true;
    }

    error = QStringLiteral("Base ROM is not a Nintendo 64 cartridge image.");
    return false;
}

struct PreparedBaseRom
{
    QString path;
    bool removeAfter = false;

    ~PreparedBaseRom()
    {
        if (this->removeAfter && !this->path.isEmpty())
        {
            QFile::remove(this->path);
        }
    }
};

bool prepareBaseRomForCli(const QString& romFilePath, PreparedBaseRom& prepared, QString& error)
{
    const QString suffix = QFileInfo(romFilePath).suffix().toLower();
    const bool archive = suffix == QStringLiteral("zip") || suffix == QStringLiteral("7z");
    if (!archive)
    {
        QFile probe(romFilePath);
        if (probe.open(QIODevice::ReadOnly))
        {
            const QByteArray magic = probe.read(4);
            probe.close();
            if (romMagicEquals(magic, 0x80, 0x37, 0x12, 0x40))
            {
                prepared.path = romFilePath;
                prepared.removeAfter = false;
                return true;
            }
        }
    }

    QByteArray bytes;
    if (!readRomBytes(romFilePath, bytes, error) || !normalizeRomToBigEndian(bytes, error))
    {
        return false;
    }

    QTemporaryFile temporaryFile(QDir::temp().filePath(QStringLiteral("mupen-mpn-base-XXXXXX.z64")));
    temporaryFile.setAutoRemove(false);
    if (!temporaryFile.open())
    {
        error = QStringLiteral("Could not create a temporary base ROM.");
        return false;
    }

    if (temporaryFile.write(bytes) != bytes.size())
    {
        const QString temporaryPath = temporaryFile.fileName();
        temporaryFile.close();
        QFile::remove(temporaryPath);
        error = QStringLiteral("Could not write a temporary base ROM.");
        return false;
    }

    prepared.path = temporaryFile.fileName();
    prepared.removeAfter = true;
    temporaryFile.close();
    return true;
}

} // namespace

QString sanitizeBoardFileName(const QString& fileName)
{
    QString sanitized = fileName;
    sanitized.replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|])")), QStringLiteral("_"));
    return sanitized.trimmed();
}

bool patchMarioPartyBoardRom(QWidget* parent,
                             const QString& boardFilePath,
                             const QString& romFilePath,
                             const QString& outputFilePath)
{
    const std::optional<PartyPlannerCliInfo> cli = resolvePartyPlannerCli();
    if (!cli.has_value())
    {
        Utilities::QtMessageBox::Error(parent,
                                       QStringLiteral("PartyPlanner64 CLI not found"),
                                       QStringLiteral("Expected a bundled CLI in Data/pp64-cli."));
        return false;
    }

    const QString nativeBoardPath = absoluteNativePath(boardFilePath);
    const QString nativeOutputPath = absoluteNativePath(outputFilePath);

    PreparedBaseRom preparedRom;
    QString prepareError;
    if (!prepareBaseRomForCli(romFilePath, preparedRom, prepareError))
    {
        Utilities::QtMessageBox::Error(parent, QStringLiteral("Failed to read base ROM"), prepareError);
        return false;
    }

    const QString nativeRomPath = absoluteNativePath(preparedRom.path);

    QString directoryError;
    if (!ensureParentDirectoryExists(nativeOutputPath, directoryError))
    {
        Utilities::QtMessageBox::Error(parent, QStringLiteral("Failed to save patched ROM"), directoryError);
        return false;
    }

    QString replaceError;
    if (!replaceExistingFile(nativeOutputPath, replaceError))
    {
        Utilities::QtMessageBox::Error(parent, QStringLiteral("Failed to save patched ROM"), replaceError);
        return false;
    }

    PartyPlannerPatchResult patchResult =
        runPartyPlannerPatch(*cli, nativeBoardPath, nativeRomPath, nativeOutputPath, false);
    if (!patchResult.success && patchResult.canForce)
    {
        bool unusedCheckBox = false;
        const bool forcePatch = Utilities::QtMessageBox::Question(
            parent,
            QStringLiteral("PartyPlanner64 reported issues with this board.\n\nOverwrite anyway?"),
            QString(),
            unusedCheckBox);
        if (forcePatch)
        {
            patchResult =
                runPartyPlannerPatch(*cli, nativeBoardPath, nativeRomPath, nativeOutputPath, true);
        }
    }

    if (!patchResult.success)
    {
        Utilities::QtMessageBox::Error(parent,
                                       QStringLiteral("Failed to patch ROM"),
                                       patchResult.output.isEmpty()
                                           ? QStringLiteral("PartyPlanner64 CLI did not produce a patched ROM.")
                                           : patchResult.output);
        return false;
    }

    const QString warnings = partyPlannerPatchWarnings(patchResult.output);
    if (!warnings.isEmpty())
    {
        Utilities::QtMessageBox::Info(parent,
                                      QStringLiteral("Patched ROM saved with warnings"),
                                      warnings);
    }

    return true;
}

QColor boardUiAccentColor(const QWidget* widget)
{
    const auto usableAccent = [](const QColor& color) {
        return color.isValid() && color.saturation() >= 60 && color.value() >= 40 && color.value() <= 210;
    };

    const QPalette palette = widget != nullptr ? widget->palette() : QPalette();
    const QColor highlight = palette.color(QPalette::Highlight);
    if (usableAccent(highlight))
    {
        return highlight;
    }

    const QColor link = palette.color(QPalette::Link);
    if (usableAccent(link))
    {
        return link;
    }

    return QColor(QStringLiteral("#2a82da"));
}

} // namespace Dialog
} // namespace UserInterface
