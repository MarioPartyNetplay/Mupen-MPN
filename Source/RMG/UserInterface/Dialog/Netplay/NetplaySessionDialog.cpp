/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#include "UserInterface/Dialog/Cheats/CheatsCommon.hpp"
#include "UserInterface/Dialog/Cheats/CheatsDialog.hpp"
#include "Utilities/QtMessageBox.hpp"
#include "Utilities/QtKeyToSdl3Key.hpp"
#include "OnScreenDisplay.hpp"
#include "NetplaySessionDialog.hpp"
#include "NetplayCommon.hpp"
#include <RMG-Core/MatchTelemetry.hpp>
#include <RMG-Core/Screenshot.hpp>
#include "Netplay/NetplayProtocol.hpp"
#include "Netplay/SocketIO/SocketIOServer.hpp"
#include "Netplay/WebRTC/TurnCredentialClient.hpp"
#include "UserInterface/Widget/Netplay/CreateNetplaySessionWidget.hpp"

#include <enet/enet.h>

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QMessageBox>
#include <QShowEvent>
#include <QAbstractButton>
#include <QAbstractItemModel>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFont>
#include <QFormLayout>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUuid>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPair>
#include <QSet>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextEdit>
#include <QTreeWidget>
#include <QDir>
#include <QDirIterator>
#include <QColor>
#include <QBrush>
#include <QFile>
#include <QFileInfo>
#include <QByteArray>
#include <QHash>
#include <QSignalBlocker>

#include <RMG-Core/Error.hpp>
#include <RMG-Core/Directories.hpp>
#include <RMG-Core/Settings.hpp>
#include <RMG-Core/Plugins.hpp>
#include <RMG-Core/CachedRomHeaderAndSettings.hpp>
#include <RMG-Core/Emulation.hpp>
#include <RMG-Core/Key.hpp>
#include <QTimer>
#include <QTimerEvent>
#include <QEventLoop>
#include <QPointer>
#include <RMG-Core/Netplay.hpp>
#include <RMG-Core/Rom.hpp>
#include <RMG-Core/Video.hpp>

#include <algorithm>

using namespace UserInterface::Dialog;
using namespace Utilities;

namespace {

constexpr int kPlayerClientIdRole = Qt::UserRole;
constexpr int kPlayerSlotRole = Qt::UserRole + 1;
constexpr int kPlayerIdRole = Qt::UserRole + 2;
constexpr int kPlayerNameRole = Qt::UserRole + 3;

void resetChatTextColor(QPlainTextEdit* edit)
{
    if (!edit) {
        return;
    }

    QTextCursor cursor = edit->textCursor();
    cursor.movePosition(QTextCursor::End);
    cursor.setCharFormat(QTextCharFormat());
    edit->setTextCursor(cursor);
}

void appendChatHtml(QPlainTextEdit* edit, const QString& html)
{
    if (!edit) {
        return;
    }

    edit->appendHtml(html);
    // appendHtml keeps the last span color as the cursor format, so the next
    // plain chat line would stay green or red.
    resetChatTextColor(edit);
}

QString formatPingLabel(int pingMs)
{
    if (pingMs < 0) {
        return QStringLiteral("0 ms");
    }
    return QStringLiteral("%1 ms").arg(pingMs);
}

bool isFullscreenToggleKey(const QKeyEvent* event)
{
    const QString binding = QString::fromStdString(
        CoreSettingsGetStringValue(SettingsID::KeyBinding_Fullscreen));
    return Utilities::QtKeyEventMatchesBinding(event, binding);
}

QString netplayGameDisplayName(const QString& goodName, const QString& file)
{
    QString gameName = goodName;
    if (gameName.endsWith(QStringLiteral("(unknown rom)")) ||
        gameName.endsWith(QStringLiteral("(unknown disk)")) ||
        gameName.isEmpty()) {
        gameName = QFileInfo(file).fileName();
    }
    return gameName;
}

void populateRomListFromBrowserDirectory(UserInterface::Widget::CreateNetplaySessionWidget* romList)
{
    if (!romList) {
        return;
    }

    const QString directory =
        QString::fromStdString(CoreSettingsGetStringValue(SettingsID::RomBrowser_Directory));
    if (directory.isEmpty()) {
        romList->RefreshDone();
        return;
    }

    QStringList filter;
    filter << QStringLiteral("*.n64") << QStringLiteral("*.N64")
           << QStringLiteral("*.z64") << QStringLiteral("*.Z64")
           << QStringLiteral("*.v64") << QStringLiteral("*.V64")
           << QStringLiteral("*.zip") << QStringLiteral("*.ZIP")
           << QStringLiteral("*.7z") << QStringLiteral("*.7Z");

    const bool recursive = CoreSettingsGetBoolValue(SettingsID::RomBrowser_Recursive);
    QDirIterator romDirIt(directory, filter, QDir::Files,
                          recursive ? QDirIterator::Subdirectories : QDirIterator::NoIteratorFlags);

    int added = 0;
    const int maxItems = CoreSettingsGetIntValue(SettingsID::RomBrowser_MaxItems);
    while (romDirIt.hasNext() && (maxItems <= 0 || added < maxItems)) {
        const QString file = romDirIt.next();
        CoreRomType type = CoreRomType::Cartridge;
        CoreRomHeader header;
        CoreRomSettings settings;
        if (!CoreGetCachedRomHeaderAndSettings(file.toStdU32String(), &type, &header, nullptr, &settings)) {
            continue;
        }
        if (type != CoreRomType::Cartridge) {
            continue;
        }
        romList->AddRomData(netplayGameDisplayName(QString::fromStdString(settings.GoodName), file),
                            QString::fromStdString(settings.MD5),
                            file);
        ++added;
    }
    romList->RefreshDone();
}

const QStringList& netplaySaveExtensions()
{
    // Do not sync controller mempaks (.mpk). Peers often have different
    // controller-pak contents; forcing a shared image desyncs lockstep.
    static const QStringList extensions = { ".eep", ".sra", ".srm", ".fla" };
    return extensions;
}

QString sanitizeSaveBaseName(QString name)
{
    const QString invalidChars = QStringLiteral(":<>\"/\\|?*");
    for (const QChar ch : invalidChars) {
        name.replace(ch, '_');
    }
    return name;
}

QString buildMupenSaveBaseNameForFormat(const CoreRomHeader& header, const CoreRomSettings& settings, int format)
{
    if (format == 0) {
        return sanitizeSaveBaseName(QString::fromStdString(header.Name));
    }

    QString base;
    const QString goodName = QString::fromStdString(settings.GoodName);
    if (!goodName.contains(QStringLiteral("(unknown rom)"))) {
        base = goodName.left(32);
    } else if (!header.Name.empty()) {
        base = QString::fromStdString(header.Name);
    } else {
        base = QStringLiteral("unknown");
    }

    const QString md5Prefix = QString::fromStdString(settings.MD5).left(8);
    return sanitizeSaveBaseName(base + "-" + md5Prefix);
}

QStringList collectSaveSyncBaseNames(const QString& romFile)
{
    QStringList saveBaseNames;
    saveBaseNames << QFileInfo(romFile).completeBaseName();

    CoreRomType type = {};
    CoreRomHeader header = {};
    CoreRomSettings defaultSettings = {};
    CoreRomSettings settings = {};
    if (CoreGetCachedRomHeaderAndSettings(romFile.toStdU32String(), &type, &header, &defaultSettings, &settings)) {
        // Include every naming scheme the core may open. Custom boards often keep
        // the stock GoodName while using a new MD5-named save; leftover GoodName
        // files must be collected/cleared or get_eeprom_path() will prefer them.
        saveBaseNames << buildMupenSaveBaseNameForFormat(header, settings, 0);
        saveBaseNames << buildMupenSaveBaseNameForFormat(header, settings, 1);
        if (!settings.GoodName.empty()) {
            saveBaseNames << sanitizeSaveBaseName(QString::fromStdString(settings.GoodName));
        }
        if (!header.Name.empty()) {
            saveBaseNames << sanitizeSaveBaseName(QString::fromStdString(header.Name));
        }
    }

    saveBaseNames.removeAll(QString());
    saveBaseNames.removeDuplicates();
    return saveBaseNames;
}

constexpr int kEepromSize = 0x800;
constexpr int kSramSize = 0x8000;
constexpr int kFlashramSize = 0x20000;

QByteArray canonicalBlankSave(const QString& extension)
{
    int size = 0;
    if (extension.compare(QStringLiteral(".eep"), Qt::CaseInsensitive) == 0) {
        size = kEepromSize;
    } else if (extension.compare(QStringLiteral(".sra"), Qt::CaseInsensitive) == 0 ||
               extension.compare(QStringLiteral(".srm"), Qt::CaseInsensitive) == 0) {
        size = kSramSize;
    } else if (extension.compare(QStringLiteral(".fla"), Qt::CaseInsensitive) == 0) {
        size = kFlashramSize;
    }

    if (size <= 0) {
        return {};
    }

    // Matches format_eeprom / format_sram / format_flashram (all 0xFF).
    return QByteArray(size, '\xff');
}

bool saveFilesHaveExtension(const QJsonArray& saveFiles, const QString& extension)
{
    for (const auto& value : saveFiles) {
        const QString filename = value.toObject().value(QStringLiteral("filename")).toString();
        if (filename.endsWith(extension, Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

void appendSavePayload(QJsonArray& saveFiles, const QString& filename, const QByteArray& data)
{
    for (const auto& value : saveFiles) {
        if (value.toObject().value(QStringLiteral("filename")).toString() == filename) {
            return;
        }
    }

    QJsonObject saveFile;
    saveFile[QStringLiteral("filename")] = filename;
    saveFile[QStringLiteral("size")] = static_cast<qint64>(data.size());
    const QByteArray compressed = qCompress(data, 6);
    if (!compressed.isEmpty() && compressed.size() < data.size()) {
        saveFile[QStringLiteral("encoding")] = QStringLiteral("zlib");
        saveFile[QStringLiteral("data")] = QString::fromLatin1(compressed.toBase64());
    } else {
        saveFile[QStringLiteral("data")] = QString::fromLatin1(data.toBase64());
    }
    saveFiles.append(saveFile);
}

void appendSaveFileIfExists(QJsonArray& saveFiles, const QDir& directory, const QString& filename)
{
    const QString filePath = directory.filePath(filename);
    QFile file(filePath);
    if (!file.exists() || file.size() <= 0 || !file.open(QIODevice::ReadOnly)) {
        return;
    }

    const QByteArray data = file.readAll();
    file.close();
    if (data.isEmpty()) {
        return;
    }

    appendSavePayload(saveFiles, filename, data);
}

void clearLocalSaveSyncCandidates(const QString& romFile, QDir& directory)
{
    for (const QString& baseName : collectSaveSyncBaseNames(romFile)) {
        for (const QString& extension : netplaySaveExtensions()) {
            QFile::remove(directory.filePath(baseName + extension));
        }
    }
}

bool writeSaveSyncFile(QDir& directory, const QString& filename, const QByteArray& data)
{
    if (filename.isEmpty() || data.isEmpty()) {
        return false;
    }

    const QString filePath = directory.filePath(filename);
    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        qWarning() << "NetplaySessionDialog: Failed to write save file" << filePath;
        return false;
    }

    if (file.write(data) != data.size()) {
        qWarning() << "NetplaySessionDialog: Failed to fully write save file" << filePath;
        file.close();
        return false;
    }

    file.close();
    return true;
}

void mirrorSaveDataToAllBaseNames(QDir& directory, const QStringList& baseNames,
                                  const QString& extension, const QByteArray& data)
{
    if (data.isEmpty()) {
        return;
    }

    for (const QString& baseName : baseNames) {
        writeSaveSyncFile(directory, baseName + extension, data);
    }
}

void applyNetplaySaveSync(const QString& romFile, const QJsonArray& saveFiles)
{
    const auto saveDirectory = CoreGetSaveDirectory();
    QDir directory(QString::fromStdString(saveDirectory.string()));
    if (!directory.exists()) {
        directory.mkpath(QStringLiteral("."));
    }

    const QStringList baseNames = collectSaveSyncBaseNames(romFile);
    clearLocalSaveSyncCandidates(romFile, directory);

    QHash<QString, QByteArray> dataByExtension;
    for (const auto& value : saveFiles) {
        const QJsonObject saveFile = value.toObject();
        const QString filename = saveFile.value(QStringLiteral("filename")).toString();
        const qint64 expectedSize = saveFile.value(QStringLiteral("size")).toVariant().toLongLong();
        const QString encodedData = saveFile.value(QStringLiteral("data")).toString();
        if (filename.isEmpty() || expectedSize <= 0) {
            continue;
        }
        // Ignore mempak payloads from older hosts — never wipe/overwrite .mpk.
        if (filename.endsWith(QStringLiteral(".mpk"), Qt::CaseInsensitive)) {
            continue;
        }

        QByteArray decodedData = QByteArray::fromBase64(encodedData.toLatin1());
        if (saveFile.value(QStringLiteral("encoding")).toString() == QStringLiteral("zlib")) {
            decodedData = qUncompress(decodedData);
        }
        if (decodedData.isEmpty()) {
            continue;
        }
        if (decodedData.size() != expectedSize) {
            qWarning() << "NetplaySessionDialog: Save sync size mismatch for" << filename
                       << "expected" << expectedSize << "got" << decodedData.size();
        }

        writeSaveSyncFile(directory, filename, decodedData);

        for (const QString& extension : netplaySaveExtensions()) {
            if (filename.endsWith(extension, Qt::CaseInsensitive) &&
                !dataByExtension.contains(extension)) {
                dataByExtension.insert(extension, decodedData);
                break;
            }
        }
    }

    static const QStringList cartridgeExtensions = {
        QStringLiteral(".eep"), QStringLiteral(".sra"),
        QStringLiteral(".srm"), QStringLiteral(".fla")
    };
    for (const QString& extension : cartridgeExtensions) {
        if (!dataByExtension.contains(extension)) {
            dataByExtension.insert(extension, canonicalBlankSave(extension));
        }
    }

    for (auto it = dataByExtension.constBegin(); it != dataByExtension.constEnd(); ++it) {
        mirrorSaveDataToAllBaseNames(directory, baseNames, it.key(), it.value());
    }
}

QJsonArray buildEnabledCheatsSnapshot(const QString& romFile)
{
    std::vector<CoreCheat> cheats;
    QJsonArray hostCheats;

    if (!CoreGetCurrentCheats(romFile.toStdU32String(), cheats))
    {
        return hostCheats;
    }

    for (const auto& cheat : cheats)
    {
        if (!CoreIsCheatEnabled(romFile.toStdU32String(), cheat))
        {
            continue;
        }

        CheatsCommon::EnableCheat(true, hostCheats, romFile, cheat, true);

        // Wildcard codes ('?' / '!') are skipped at apply time unless the selected
        // option travels with the netplay payload.
        if (cheat.HasOptions)
        {
            CoreCheatOption option;
            if (CoreGetCheatOption(romFile.toStdU32String(), cheat, option))
            {
                CheatsCommon::SetCheatOption(true, hostCheats, romFile, cheat, option);
            }
        }
    }

    return hostCheats;
}

QJsonArray buildSaveSyncFiles(const QString& romFile)
{
    QJsonArray saveFiles;
    const auto saveDirectory = CoreGetSaveDirectory();
    const QDir directory(QString::fromStdString(saveDirectory.string()));
    const QStringList baseNames = collectSaveSyncBaseNames(romFile);

    CoreRomType type = {};
    CoreRomHeader header = {};
    CoreRomSettings defaultSettings = {};
    CoreRomSettings settings = {};
    const bool haveRomInfo = CoreGetCachedRomHeaderAndSettings(
        romFile.toStdU32String(), &type, &header, &defaultSettings, &settings);
    const int format = CoreSettingsGetIntValue(SettingsID::Core_SaveFileNameFormat);

    // Match mupen64plus get_*_path(): prefer a non-empty legacy GoodName save, else
    // the configured SaveFilenameFormat name. Syncing only that file (then mirroring
    // it on clients) keeps every peer on the same EEPROM the host will open.
    for (const QString& extension : netplaySaveExtensions()) {
        QString chosenFilename;

        if (haveRomInfo && !settings.GoodName.empty()) {
            const QString legacyName =
                sanitizeSaveBaseName(QString::fromStdString(settings.GoodName)) + extension;
            const QFileInfo legacyInfo(directory.filePath(legacyName));
            if (legacyInfo.exists() && legacyInfo.size() > 0) {
                chosenFilename = legacyName;
            }
        }

        if (chosenFilename.isEmpty() && haveRomInfo) {
            const QString formattedName =
                buildMupenSaveBaseNameForFormat(header, settings, format) + extension;
            const QFileInfo formattedInfo(directory.filePath(formattedName));
            if (formattedInfo.exists() && formattedInfo.size() > 0) {
                chosenFilename = formattedName;
            }
        }

        if (chosenFilename.isEmpty()) {
            for (const QString& baseName : baseNames) {
                const QString candidate = baseName + extension;
                const QFileInfo candidateInfo(directory.filePath(candidate));
                if (candidateInfo.exists() && candidateInfo.size() > 0) {
                    chosenFilename = candidate;
                    break;
                }
            }
        }

        if (!chosenFilename.isEmpty()) {
            appendSaveFileIfExists(saveFiles, directory, chosenFilename);
        }
    }

    // Missing cartridge saves must still travel as canonical 0xFF images. The
    // core formats absent files to 0xFF, but a leftover 0-byte file becomes
    // uninitialized RAM instead — and the host previously never wrote blanks.
    QString blankBase;
    if (haveRomInfo) {
        blankBase = buildMupenSaveBaseNameForFormat(header, settings, format);
    } else if (!baseNames.isEmpty()) {
        blankBase = baseNames.first();
    }
    static const QStringList cartridgeExtensions = {
        QStringLiteral(".eep"), QStringLiteral(".sra"),
        QStringLiteral(".srm"), QStringLiteral(".fla")
    };
    for (const QString& extension : cartridgeExtensions) {
        if (blankBase.isEmpty() || saveFilesHaveExtension(saveFiles, extension)) {
            continue;
        }
        appendSavePayload(saveFiles, blankBase + extension, canonicalBlankSave(extension));
    }

    return saveFiles;
}

QJsonObject buildCoreSettingsSyncPayload(const QString& romFile)
{
    CoreNetplaySyncSettings settings;
    if (!CoreBuildNetplaySyncSettings(romFile.toStdU32String(), settings))
    {
        return {};
    }

    QJsonObject payload;
    payload[QStringLiteral("countPerOp")] = settings.countPerOp;
    payload[QStringLiteral("countPerOpDenomPot")] = settings.countPerOpDenomPot;
    payload[QStringLiteral("disableExtraMem")] = settings.disableExtraMem;
    payload[QStringLiteral("siDmaDuration")] = settings.siDmaDuration;
    payload[QStringLiteral("cpuEmulator")] = settings.cpuEmulator;
    payload[QStringLiteral("saveType")] = settings.saveType;
    payload[QStringLiteral("transferPak")] = settings.transferPak;
    if (!settings.rspPluginName.empty()) {
        payload[QStringLiteral("rspPlugin")] =
            QString::fromStdString(settings.rspPluginName);
    }
    if (!settings.gfxPluginName.empty()) {
        payload[QStringLiteral("gfxPlugin")] =
            QString::fromStdString(settings.gfxPluginName);
    }
    return payload;
}

bool localPluginsMatchHostSync(const QJsonObject& coreSettings, const QString& romMd5, QString* mismatchOut)
{
    const QString hostRsp = coreSettings.value(QStringLiteral("rspPlugin")).toString().trimmed();
    const QString hostGfx = coreSettings.value(QStringLiteral("gfxPlugin")).toString().trimmed();
    // Older hosts omit plugin names — skip the check rather than block start.
    if (hostRsp.isEmpty() && hostGfx.isEmpty()) {
        return true;
    }

    const QList<QString> localPlugins = NetplayCommon::GetPluginNames(romMd5);
    const QString localRsp = localPlugins.value(0).trimmed();
    const QString localGfx = localPlugins.value(1).trimmed();

    if (!hostRsp.isEmpty() && !localRsp.isEmpty() &&
        QString::compare(hostRsp, localRsp, Qt::CaseInsensitive) != 0) {
        if (mismatchOut) {
            *mismatchOut = QStringLiteral("RSP plugin mismatch (host: %1, local: %2)")
                               .arg(hostRsp, localRsp);
        }
        return false;
    }
    if (!hostGfx.isEmpty() && !localGfx.isEmpty() &&
        QString::compare(hostGfx, localGfx, Qt::CaseInsensitive) != 0) {
        if (mismatchOut) {
            *mismatchOut = QStringLiteral("GFX plugin mismatch (host: %1, local: %2)")
                               .arg(hostGfx, localGfx);
        }
        return false;
    }
    return true;
}

}

NetplaySessionDialog::NetplaySessionDialog(QWidget *parent, Netplay::NetplayCoordinator* coordinator, QString sessionFile) 
    : QDialog(parent), coordinator(coordinator), sessionFile(sessionFile)
{
    this->setupUi(this);
    this->setWindowIcon(QIcon(":Resource/RMG.png"));
    this->setWindowFlags(this->windowFlags() | Qt::WindowMinimizeButtonHint);

    // Session dialog stays open during play and would otherwise steal keyboard
    // focus from the render window. Forward keys to the core unless the user
    // is typing in chat (or editing another text field).
    qApp->installEventFilter(this);
    this->chatLineEdit->setFocusPolicy(Qt::ClickFocus);

    this->playerTreeWidget->setRootIsDecorated(false);
    this->playerTreeWidget->setItemsExpandable(false);
    this->playerTreeWidget->setSelectionMode(QAbstractItemView::SingleSelection);
    this->playerTreeWidget->setDragEnabled(false);
    this->playerTreeWidget->setAcceptDrops(false);
    this->playerTreeWidget->setDropIndicatorShown(false);
    this->playerTreeWidget->setDragDropMode(QAbstractItemView::NoDragDrop);
    this->playerTreeWidget->header()->setStretchLastSection(true);
    this->playerTreeWidget->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    this->playerTreeWidget->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    this->playerTreeWidget->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    this->playerTreeWidget->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    this->gameNameLineEdit->setFocusPolicy(Qt::NoFocus);
    connect(this->playerTreeWidget, &QTreeWidget::itemSelectionChanged,
            this, &NetplaySessionDialog::updateLobbyActionButtons);
    if (this->horizontalLayout_2) {
        this->horizontalLayout_2->setStretch(0, 3);
        this->horizontalLayout_2->setStretch(1, 2);
    }

    // Parse session JSON
    QJsonDocument sessionDoc = QJsonDocument::fromJson(sessionFile.toUtf8());
    QJsonObject sessionJson = sessionDoc.object();
    this->sessionJson = sessionJson;
    this->romFile = sessionJson.value("rom_path").toString();

    {
        Netplay::applyNetplayConnectionSettings(Netplay::NetplayConnectionMode::Direct,
                                                sessionJson.value("use_upnp").toBool(false));
    }

    this->sessionSlot = sessionJson.value("slot").toInt(sessionJson.value("slotIndex").toInt(-1));
    if (this->sessionSlot < 0 && this->coordinator) {
        this->sessionSlot = this->coordinator->getGameSession().localSlot;
    }

        if (this->sessionJson.value("is_hosting").toBool(false) || this->isLocalSessionHost())
    {
        const int hostingPort = sessionJson.value("server_port").toInt(Netplay::kDefaultNetplayHostingPort);
        const bool showInBrowser = sessionJson.value("show_in_browser").toBool(false);
        const bool useNat = sessionJson.value("use_nat_traversal").toBool(false);
        QString connectAddress = sessionJson.value("connect_address").toString(
            sessionJson.value("public_address").toString());
        if (connectAddress.isEmpty()) {
            connectAddress = Netplay::localNetworkAddress();
            if (connectAddress.isEmpty()) {
                connectAddress = QStringLiteral("127.0.0.1");
            }
            this->sessionJson.insert("public_address", connectAddress);
            this->sessionJson.insert("connect_address", connectAddress);
            this->sessionJson.insert("public_port", hostingPort);
            this->sessionJson.insert("connect_port", hostingPort);
        }
        if (useNat) {
            this->sessionJson.insert("use_nat_traversal", true);
            this->sessionJson.insert(
                "connection_mode",
                Netplay::netplayConnectionModeToString(Netplay::NetplayConnectionMode::TraversalServer));
        }
        this->sessionFile = QJsonDocument(this->sessionJson).toJson(QJsonDocument::Compact);

        if (showInBrowser || useNat) {
            if (showInBrowser) {
                this->indexClient = std::make_unique<Netplay::NetplayIndexClient>(this);
                connect(this->indexClient.get(), &Netplay::NetplayIndexClient::published,
                        this, [](const QString& key) {
                    qDebug() << "Updated session index:" << key;
                });
                connect(this->indexClient.get(), &Netplay::NetplayIndexClient::publishFailed,
                        this, [](const QString& reason) {
                    qWarning() << "Failed to update session index:" << reason;
                });
            }
            this->beginHostBrowserRegistration(static_cast<uint16_t>(hostingPort), showInBrowser);
        } else {
            this->fetchPublicIpAddress();
        }
    }

    // Connect coordinator signals
    connect(this->coordinator, &Netplay::NetplayCoordinator::playersUpdated, this,
            [this](const QList<Netplay::SocketIOClient::PlayerInfo>& players) {
        const QStringList previousIds = this->m_publishedSessionPlayerIds;
        this->on_coordinator_playersUpdated(players);

        // Only republish the browse index when lobby membership changes.
        // Port remaps (reorder) must not hammer the session index / NAT server.
        QStringList currentIds;
        currentIds.reserve(players.size());
        for (const auto& player : players) {
            const QString id =
                !player.id.isEmpty() ? player.id
                                     : (!player.clientId.isEmpty() ? player.clientId : player.name);
            if (!id.isEmpty()) {
                currentIds.append(id);
            }
        }
        std::sort(currentIds.begin(), currentIds.end());
        if (currentIds != previousIds) {
            this->m_publishedSessionPlayerIds = currentIds;
            this->publishHostSessionIndex(this->coordinator->isInGame());
        }
    });
    connect(this->coordinator, &Netplay::NetplayCoordinator::playerPingsUpdated,
            this, &NetplaySessionDialog::refreshPlayersListWidget);
    connect(this->coordinator, &Netplay::NetplayCoordinator::gameStarted, this,
            [this](const Netplay::NetplayCoordinator::GameSession& session) {
        this->on_coordinator_gameStarted(session.localSlot, session.syncEpoch);
        this->publishHostSessionIndex(true);
    });
    connect(this->coordinator, &Netplay::NetplayCoordinator::chatMessageReceived,
            this, &NetplaySessionDialog::on_coordinator_chatMessageReceived);
    connect(this->coordinator, &Netplay::NetplayCoordinator::motdReceived, 
            this, &NetplaySessionDialog::on_coordinator_motdReceived);
    connect(this->coordinator, &Netplay::NetplayCoordinator::cheatsUpdated,
            this, &NetplaySessionDialog::on_coordinator_cheatsUpdated);
    connect(this->coordinator, &Netplay::NetplayCoordinator::saveSyncReceived,
            this, &NetplaySessionDialog::on_coordinator_saveSyncReceived);
    connect(this->coordinator, &Netplay::NetplayCoordinator::coreSettingsSyncReceived,
            this, &NetplaySessionDialog::on_coordinator_coreSettingsSyncReceived);
    connect(this->coordinator, &Netplay::NetplayCoordinator::inputDelayChanged,
            this, [this](int frames) {
        QSignalBlocker blocker(this->bufferDelaySpinBox);
        this->bufferDelaySpinBox->setValue(frames);

        if (this->m_lastDisplayedBufferDelay >= 0 &&
            frames != this->m_lastDisplayedBufferDelay) {
            const QString changeMessage = QStringLiteral("Buffer changed to %1").arg(frames);
            const bool shareInChat = CoreSettingsGetBoolValue(SettingsID::GUI_NetplayShareSystemMessagesInChat);

            if (shareInChat && this->isLocalSessionHost()) {
                this->coordinator->sendChatMessage(changeMessage);
            } else if (!shareInChat) {
                appendChatHtml(this->chatPlainTextEdit, QStringLiteral("<i>%1</i>").arg(changeMessage));
                if (CoreSettingsGetBoolValue(SettingsID::GUI_OnScreenDisplayNetplayBufferAlerts)) {
                    OnScreenDisplaySetMessage(changeMessage.toStdString());
                }
            }
        }
        this->m_lastDisplayedBufferDelay = frames;
    });
    connect(this->coordinator, &Netplay::NetplayCoordinator::desyncDetected,
            this, [this](const QString& reason) {
        const QString message = QStringLiteral("Desync detected: %1").arg(reason);
        const bool shareInChat = CoreSettingsGetBoolValue(SettingsID::GUI_NetplayShareSystemMessagesInChat);

        if (shareInChat) {
            this->coordinator->sendChatMessage(message);
            return;
        }

        const QString escapedReason = reason.toHtmlEscaped();
        appendChatHtml(this->chatPlainTextEdit, 
            QStringLiteral("<span style=\"color:#ff6666;\"><b>Desync detected:</b> %1</span>").arg(escapedReason));
        if (CoreSettingsGetBoolValue(SettingsID::GUI_OnScreenDisplayNetplayDesyncAlerts)) {
            OnScreenDisplaySetMessage(message.toStdString());
        }
    });
    connect(this->coordinator, &Netplay::NetplayCoordinator::peerInputStalled,
            this, [this](int playerSlot, uint32_t frameNumber) {
        const QString message =
            QStringLiteral("Input stall: using last known input for player %1 (starting at frame %2)")
                .arg(playerSlot)
                .arg(frameNumber);
        const bool shareInChat =
            CoreSettingsGetBoolValue(SettingsID::GUI_NetplayShareSystemMessagesInChat);

        if (shareInChat) {
            this->coordinator->sendChatMessage(message);
            return;
        }

        appendChatHtml(this->chatPlainTextEdit, 
            QStringLiteral("<span style=\"color:#ffaa44;\"><b>Input stall:</b> player %1 at frame %2</span>")
                .arg(playerSlot)
                .arg(frameNumber));
        if (CoreSettingsGetBoolValue(SettingsID::GUI_OnScreenDisplayNetplayBufferAlerts)) {
            OnScreenDisplaySetMessage(message.toStdString());
        }
    });
    
    // Publish the host's already-enabled cheats as the session list.
    if (this->isLocalSessionHost())
    {
        this->syncHostSessionState();
    }

    // Connect to connection state signals to enable/disable chat
    connect(this->coordinator, &Netplay::NetplayCoordinator::connected, this, &NetplaySessionDialog::on_netplay_connected);
    connect(this->coordinator, &Netplay::NetplayCoordinator::disconnected, this, &NetplaySessionDialog::on_netplay_disconnected);
    connect(this->coordinator, &Netplay::NetplayCoordinator::stateChanged, this, &NetplaySessionDialog::on_coordinator_stateChanged);
    connect(this->coordinator, &Netplay::NetplayCoordinator::emulationBeginReceived,
            this, [this]() {
        this->m_emulationBeginReceived = true;
        if (this->m_hostSessionSyncRetryTimerId != -1) {
            this->killTimer(this->m_hostSessionSyncRetryTimerId);
            this->m_hostSessionSyncRetryTimerId = -1;
        }
        if (this->m_clientSessionPrepWatchdogTimerId != -1) {
            this->killTimer(this->m_clientSessionPrepWatchdogTimerId);
            this->m_clientSessionPrepWatchdogTimerId = -1;
        }
        this->tryCompletePendingGameStart();
    });
    connect(this->coordinator, &Netplay::NetplayCoordinator::askCloseGameForAll,
            this, &NetplaySessionDialog::on_askCloseGameForAll);
    connect(this->coordinator, &Netplay::NetplayCoordinator::closingGameForAll,
            this, &NetplaySessionDialog::on_closingGameForAll);
    connect(this->coordinator, &Netplay::NetplayCoordinator::lobbyReadyForNextMatch,
            this, &NetplaySessionDialog::on_lobbyReadyForNextMatch);
    connect(this->coordinator, &Netplay::NetplayCoordinator::localMatchEmulationStopped,
            this, &NetplaySessionDialog::on_localMatchEmulationStopped);
    connect(this->coordinator, &Netplay::NetplayCoordinator::playerKicked,
            this, &NetplaySessionDialog::on_coordinator_playerKicked);
    connect(this->coordinator, &Netplay::NetplayCoordinator::roomClosed,
            this, &NetplaySessionDialog::on_coordinator_roomClosed);
    connect(this->coordinator, &Netplay::NetplayCoordinator::sessionGameChanged,
            this, &NetplaySessionDialog::on_coordinator_sessionGameChanged);
    const int initialBufferDelay = sessionJson.value("buffer_delay").toInt(this->coordinator->getInputDelayFrames());
    this->bufferDelaySpinBox->setValue(initialBufferDelay);
    this->coordinator->setInputDelayFrames(initialBufferDelay);
    connect(this->coordinator, &Netplay::NetplayCoordinator::roomJoined,
            this, [this](const QString&, int slot) {
        this->sessionSlot = slot;
        QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
        QJsonObject sessionJson = sessionDoc.object();
        sessionJson.insert("slot", slot);
        sessionJson.insert("slotIndex", slot);
        this->sessionFile = QJsonDocument(sessionJson).toJson(QJsonDocument::Compact);
        this->applyHostOnlyControlsVisibility();
    });

    const bool isHost = this->isLocalSessionHost();
    this->bufferDelaySpinBox->setReadOnly(!isHost);
    connect(this->bufferDelaySpinBox, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this](int value) {
        if (!this->isLocalSessionHost()) {
            return;
        }
        this->coordinator->sendInputDelayUpdate(value);
        QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
        QJsonObject sessionJson = sessionDoc.object();
        sessionJson.insert("buffer_delay", value);
        this->sessionFile = QJsonDocument(sessionJson).toJson(QJsonDocument::Compact);
    });
    if (this->isLocalSessionHost()) {
        this->coordinator->sendInputDelayUpdate(initialBufferDelay);
    }


    // Disable chat input and send button by default
    this->chatLineEdit->setEnabled(false);
    this->sendPushButton->setEnabled(false);

    // Enable chat immediately if we're already in an active session state.
    const auto currentState = this->coordinator->getCurrentState();
    if (currentState == Netplay::NetplayCoordinator::Connected ||
        currentState == Netplay::NetplayCoordinator::InLobby ||
        currentState == Netplay::NetplayCoordinator::InGame) {
        this->chatLineEdit->setEnabled(true);
        this->sendPushButton->setEnabled(!this->chatLineEdit->text().isEmpty());
    }

    this->publishHostSessionIndex(currentState == Netplay::NetplayCoordinator::InGame);

    if (this->startPushButton) {
        this->startPushButton->setEnabled(false);
    }
    if (this->cheatsPushButton) {
        this->cheatsPushButton->setIcon(QIcon::fromTheme("code-box-line"));
    }

    // Display session information
    if (!sessionJson.isEmpty()) {
        const QString gameName = sessionJson.value("game_name").toString();
        if (!gameName.isEmpty()) {
            this->setWindowTitle(gameName);
        }

        if (this->sessionNameLineEdit) {
            this->sessionNameLineEdit->setText(sessionJson.value("room_name").toString());
            this->sessionNameLineEdit->setReadOnly(true);
        }

        if (this->gameNameLineEdit) {
            this->gameNameLineEdit->setText(gameName);
            this->gameNameLineEdit->setReadOnly(true);
        }
        this->updateChangeGameButton(gameName);

        this->updateConnectInfoDisplay();
        if (this->coordinator) {
            QString localMd5 = sessionJson.value(QStringLiteral("local_md5")).toString();
            if (localMd5.isEmpty() && !this->romFile.isEmpty()) {
                localMd5 = this->expectedSessionMd5();
            }
            this->coordinator->reportLocalRomMd5(localMd5);
        }
    }

    this->updateCheatsTreeWidget();
    // Populate initial player list from coordinator snapshot to avoid missing
    // early join updates that may have fired before this dialog connected.
    QList<Netplay::SocketIOClient::PlayerInfo> currentPlayers = this->coordinator->getPlayerList();
    if (!currentPlayers.isEmpty())
    {
        this->on_coordinator_playersUpdated(currentPlayers);
    }
    else
    {
        Netplay::SocketIOClient::PlayerInfo hostPlayer;
        hostPlayer.name = sessionJson.value("player_name").toString("Host");
        hostPlayer.slot = 0;
        hostPlayer.clientId = QStringLiteral("host");
        hostPlayer.id = QStringLiteral("host");
        hostPlayer.isReady = true;
        hostPlayer.romMd5 = this->expectedSessionMd5();
        this->on_coordinator_playersUpdated({hostPlayer});
    }

    qDebug() << "Netplay Session created:" << sessionJson.value("player_name").toString("Host")
             << "at" << sessionJson.value("server_address").toString() << ":"
             << sessionJson.value("server_port").toInt();

    this->applyHostOnlyControlsVisibility();
    this->setupAnalytics();
}

NetplaySessionDialog::~NetplaySessionDialog(void)
{
    qApp->removeEventFilter(this);
    this->shutdownSession();
}

bool NetplaySessionDialog::isSessionShutdown() const
{
    return this->m_sessionShutdown;
}

void NetplaySessionDialog::notifyEmulationFullyStopped()
{
    if (!this->m_sessionShutdown) {
        return;
    }

    if (this->m_emulationStopLoop) {
        this->m_emulationStopLoop->quit();
    }
}

bool NetplaySessionDialog::netplayExitNeedsConfirmation() const
{
    if (CoreIsEmulationRunning() || CoreIsEmulationPaused()) {
        return true;
    }

    if (!this->coordinator) {
        return false;
    }

    const auto state = this->coordinator->getCurrentState();
    return state == Netplay::NetplayCoordinator::InGame ||
           state == Netplay::NetplayCoordinator::StartingGame;
}

bool NetplaySessionDialog::beginLeaveNetplay()
{
    if (this->m_sessionShutdown || !this->netplayExitNeedsConfirmation()) {
        return true;
    }

    this->showLeaveNetplayConfirmation();
    return false;
}

void NetplaySessionDialog::showLeaveNetplayConfirmation()
{
    if (this->m_leavePromptBox) {
        this->m_leavePromptBox->raise();
        this->m_leavePromptBox->activateWindow();
        return;
    }

    auto* box = new QMessageBox(this);
    box->setIcon(QMessageBox::Question);
    box->setWindowTitle(QStringLiteral("Leave netplay"));
    box->setText(QStringLiteral("A game is running. Leave this netplay session?"));
    box->setInformativeText(QStringLiteral("The game will stop. The save on disk stays where you left off."));
    box->setStandardButtons(QMessageBox::Yes | QMessageBox::No);
    box->setDefaultButton(QMessageBox::No);
    box->setWindowModality(Qt::NonModal);
    box->setWindowFlag(Qt::WindowStaysOnTopHint, true);
    this->m_leavePromptBox = box;

    connect(box, &QDialog::finished, this, [this, box](int result) {
        if (this->m_leavePromptBox == box) {
            this->m_leavePromptBox = nullptr;
        }
        box->deleteLater();
        if (result == QMessageBox::Yes && !this->m_sessionShutdown) {
            this->reject();
        }
    });
    box->show();
    box->raise();
    box->activateWindow();
}

void NetplaySessionDialog::stopLocalEmulationForExit()
{
    if (!(CoreIsEmulationRunning() || CoreIsEmulationPaused())) {
        return;
    }

    if (CoreIsEmulationPaused()) {
        CoreResumeEmulation();
    }
    CoreStopEmulation();

    // VidExt_Quit blocks on the GUI thread, so this wait has to keep pumping
    // events or the emulation thread never finishes and the window never restores.
    // Stopping also lets the core flush the current save, which is what a later
    // session resumes from.
    QEventLoop loop;
    this->m_emulationStopLoop = &loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    timeout.start(15000);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
    this->m_emulationStopLoop = nullptr;
}

void NetplaySessionDialog::shutdownSession(void)
{
    if (this->m_sessionShutdown)
    {
        return;
    }
    this->m_sessionShutdown = true;

    if (this->m_analyticsTimerId != -1)
    {
        this->killTimer(this->m_analyticsTimerId);
        this->m_analyticsTimerId = -1;
    }
    this->publishAnalyticsGameEnded();
    if (this->m_analytics)
    {
        this->m_analytics->shutdown();
        this->m_analytics = nullptr;
    }

    if (this->m_leavePromptBox) {
        this->m_leavePromptBox->close();
    }
    if (this->m_closePromptBox) {
        this->m_closePromptBox->close();
    }

    // Stop the match before tearing down netplay so the main window can
    // restore and the core can flush the save you would resume from.
    this->stopLocalEmulationForExit();

    if (this->hostRegistry)
    {
        this->hostRegistry->stopHosting(true);
        this->hostRegistry.reset();
    }

    CoreSetEmbeddedNetplayState(false, 0);
    CoreClearNetplaySyncSettings();

    if (this->coordinator)
    {
        if (this->coordinator->isRoomMatchActive() && !this->coordinator->isClosePending()) {
            this->coordinator->notifyLocalEmulationStopped();
        }

        if (this->coordinator->isInGame())
        {
            this->coordinator->endGame();
        }

        const bool wasHosting = this->coordinator->isHostingServer();
        this->coordinator->leaveRoom();

        if (wasHosting && this->coordinator->isHostingServer())
        {
            this->coordinator->stopHosting();
        }
        if (!wasHosting)
        {
            this->coordinator->stopJuiceJoinSoon();
        }
    }
}

void NetplaySessionDialog::beginHostBrowserRegistration(uint16_t hostingPort, bool listInBrowser)
{
    this->hostRegistry = std::make_unique<Netplay::NetplayHostRegistry>(this);

    connect(this->hostRegistry.get(), &Netplay::NetplayHostRegistry::hostRegistered,
            this, [this, hostingPort](const QString& hostCode, const QString& publicAddress, int signalingPort) {
        Q_UNUSED(signalingPort);
        qDebug() << "Browse host code:" << hostCode << "server endpoint:" << publicAddress;

        this->sessionJson.insert("host_code", hostCode);
        const bool useNat = this->sessionJson.value(QStringLiteral("use_nat_traversal")).toBool(false);
        this->sessionJson.insert("use_nat_traversal", useNat);
        this->sessionJson.insert(
            "connection_mode",
            Netplay::netplayConnectionModeToString(useNat ? Netplay::NetplayConnectionMode::TraversalServer
                                                         : Netplay::NetplayConnectionMode::Direct));
        this->sessionJson.insert("public_port", hostingPort);
        this->sessionJson.insert("connect_port", hostingPort);
        if (Netplay::isUsableConnectAddress(publicAddress)) {
            this->sessionJson.insert("public_address", publicAddress);
            this->sessionJson.insert("connect_address", publicAddress);
        }
        this->sessionFile = QJsonDocument(this->sessionJson).toJson(QJsonDocument::Compact);
        this->updateConnectInfoDisplay();
        if (useNat && this->coordinator) {
            this->coordinator->startJuiceHosting(hostCode, static_cast<quint16>(hostingPort));
        }
        this->publishHostSessionIndex(this->coordinator && this->coordinator->isInGame());
        this->publishAnalyticsLobby();
    });

    connect(this->hostRegistry.get(), &Netplay::NetplayHostRegistry::hostRegistrationFailed,
            this, [this](const QString& reason) {
        qWarning() << "Browse registration failed:" << reason;
        QLineEdit* publicIpEdit = this->findChild<QLineEdit*>("publicIpLineEdit");
        if (publicIpEdit) {
            publicIpEdit->setText(QStringLiteral("Browser registration failed"));
        }
    });

    if (this->coordinator && this->coordinator->getHostingServer()) {
        if (ENetHost* signalingHost = this->coordinator->getHostingServer()->enetHost()) {
            this->hostRegistry->attachSignalingHost(signalingHost);
        } else {
            qWarning() << "NAT punch registry has no signaling socket";
        }
    }

    const QString hostCode = this->sessionJson.value("host_code").toString();
    if (!hostCode.isEmpty()) {
        this->hostRegistry->resumeHosting(hostCode, hostingPort, listInBrowser);
        const bool useNat = this->sessionJson.value(QStringLiteral("use_nat_traversal")).toBool(false);
        if (useNat && this->coordinator) {
            this->sessionJson.insert("use_nat_traversal", true);
            this->sessionJson.insert(
                "connection_mode",
                Netplay::netplayConnectionModeToString(Netplay::NetplayConnectionMode::TraversalServer));
            this->sessionFile = QJsonDocument(this->sessionJson).toJson(QJsonDocument::Compact);
            this->coordinator->startJuiceHosting(hostCode, hostingPort);
        }
    } else {
        this->hostRegistry->startHosting(hostingPort, listInBrowser);
    }

    this->fetchPublicIpAddress();
}

void NetplaySessionDialog::updateConnectInfoDisplay(void)
{
    if (!this->publicIpLineEdit) {
        return;
    }

    const QString hostCode = this->sessionJson.value("host_code").toString();
    const QString publicAddress = this->sessionJson.value("public_address").toString();
    const int publicPort = this->sessionJson.value("public_port")
                               .toInt(this->sessionJson.value("server_port")
                                          .toInt(Netplay::kDefaultNetplayHostingPort));

    if (!hostCode.isEmpty()) {
        this->publicIpLineEdit->setText(hostCode);
        if (this->sessionJson.value(QStringLiteral("use_nat_traversal")).toBool(false)) {
            this->publicIpLineEdit->setToolTip(QStringLiteral(
                "NAT traversal is running. Share this code. The lobby is not published again until it changes."));
        }
    } else if (publicAddress.isEmpty()) {
        this->publicIpLineEdit->setText(QStringLiteral("Resolving..."));
    } else {
        this->publicIpLineEdit->setText(QString("%1:%2").arg(publicAddress, QString::number(publicPort)));
    }
}

void NetplaySessionDialog::fetchPublicIpAddress(void)
{
    QUrl url(QStringLiteral("http://checkip.amazonaws.com/"));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "RMG-Netplay/1.0");

    QNetworkReply* reply = this->networkManager.get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            const QString responseData = QString::fromUtf8(reply->readAll()).trimmed();
            if (Netplay::isUsableConnectAddress(responseData)) {
                this->publicIpAddress = responseData;
                this->sessionJson.insert("public_address", responseData);
                this->sessionJson.insert("connect_address", responseData);
                const int connectPort = this->sessionJson.value("server_port")
                                            .toInt(Netplay::kDefaultNetplayHostingPort);
                this->sessionJson.insert("public_port", connectPort);
                this->sessionJson.insert("connect_port", connectPort);
                this->sessionFile = QJsonDocument(this->sessionJson).toJson(QJsonDocument::Compact);
            }
        } else {
            qWarning() << "Failed to fetch public IP:" << reply->errorString();
        }

        reply->deleteLater();
        this->publishHostSessionIndex(this->coordinator && this->coordinator->isInGame());
        this->updateConnectInfoDisplay();
    });
}

QJsonObject NetplaySessionDialog::analyticsSession(void) const
{
    QJsonObject json = QJsonDocument::fromJson(this->sessionFile.toUtf8()).object();
    if (json.isEmpty())
    {
        json = this->sessionJson;
    }
    return json;
}

QJsonArray NetplaySessionDialog::analyticsCheatList(void) const
{
    QJsonArray cheats;
    const QJsonArray stored = this->analyticsSession().value(QStringLiteral("cheats")).toArray();
    for (const QJsonValue& value : stored)
    {
        if (value.isString())
        {
            const QString name = value.toString().trimmed();
            if (!name.isEmpty())
            {
                QJsonObject cheat;
                cheat.insert(QStringLiteral("name"), name);
                cheats.append(cheat);
            }
            continue;
        }

        const QJsonObject object = value.toObject();
        if (!object.contains(QStringLiteral("codes")) || object.value(QStringLiteral("codes")).toArray().isEmpty())
        {
            continue;
        }

        QString name = object.value(QStringLiteral("name")).toString().trimmed();
        const QJsonObject option = object.value(QStringLiteral("option")).toObject();
        const QString optionName = option.value(QStringLiteral("name")).toString().trimmed();
        if (!optionName.isEmpty())
        {
            name += QStringLiteral(" (") + optionName + QStringLiteral(")");
        }
        if (name.isEmpty())
        {
            continue;
        }

        QJsonArray codeLines;
        for (const QJsonValue& codeValue : object.value(QStringLiteral("codes")).toArray())
        {
            const QJsonObject code = codeValue.toObject();
            const quint32 address = static_cast<quint32>(code.value(QStringLiteral("address")).toInteger());
            QString valueText = QStringLiteral("%1")
                                    .arg(static_cast<quint32>(code.value(QStringLiteral("value")).toInteger()) & 0xFFFFFFFFu,
                                         4, 16, QChar('0'))
                                    .toUpper();
            if (code.value(QStringLiteral("use_option")).toBool() && !option.isEmpty())
            {
                const int optionSize = code.value(QStringLiteral("option_size")).toInt();
                const int optionIndex = code.value(QStringLiteral("option_index")).toInt();
                quint32 optionValue = static_cast<quint32>(option.value(QStringLiteral("value")).toInteger());
                if (code.value(QStringLiteral("negate_option")).toBool() && optionSize > 0)
                {
                    const quint32 mask = optionSize >= 8 ? 0xFFFFFFFFu : ((1u << (optionSize * 4)) - 1u);
                    optionValue = (~optionValue + 1u) & mask;
                }
                const QString optionText = QStringLiteral("%1").arg(optionValue, optionSize, 16, QChar('0')).toUpper();
                if (optionIndex >= 0 && optionSize > 0 && optionIndex + optionSize <= valueText.size())
                {
                    valueText.replace(optionIndex, optionSize, optionText);
                }
            }
            codeLines.append(QStringLiteral("%1 %2")
                                 .arg(address, 8, 16, QChar('0'))
                                 .arg(valueText)
                                 .toUpper());
        }

        QJsonObject cheat;
        cheat.insert(QStringLiteral("name"), name);
        if (!codeLines.isEmpty())
        {
            cheat.insert(QStringLiteral("codes"), codeLines);
        }
        cheats.append(cheat);
    }
    return cheats;
}

QJsonArray NetplaySessionDialog::analyticsPlayers(bool includeStats) const
{
    const CoreMatchTelemetrySnapshot snapshot = includeStats ? CoreMatchTelemetryGetSnapshot()
                                                             : CoreMatchTelemetrySnapshot{};
    const bool useStats = includeStats && (snapshot.valid || snapshot.onResultsScreen);

    QJsonArray players;
    QSet<int> seenSlots;
    for (const auto& player : this->m_cachedPlayers)
    {
        if (player.isSpectator || player.slot < 0 || player.slot >= 4)
        {
            continue;
        }

        const int slot = player.slot + 1;
        if (seenSlots.contains(slot))
        {
            continue;
        }
        seenSlots.insert(slot);

        const bool isHost = player.clientId == QStringLiteral("host") || player.id == QStringLiteral("host");
        QString nickname = player.name.trimmed();
        if (nickname.isEmpty())
        {
            nickname = QStringLiteral("P%1").arg(slot);
        }

        QJsonObject object;
        object.insert(QStringLiteral("slot"), slot);
        object.insert(QStringLiteral("nickname"), nickname);
        object.insert(QStringLiteral("is_host"), isHost);
        object.insert(QStringLiteral("is_com"), false);

        if (useStats)
        {
            for (const CoreMatchTelemetryPlayer& ramPlayer : snapshot.players)
            {
                if (!ramPlayer.active || ramPlayer.slot != slot)
                {
                    continue;
                }
                object.insert(QStringLiteral("is_com"), ramPlayer.isCom);
                if (!ramPlayer.character.empty())
                {
                    object.insert(QStringLiteral("character"), QString::fromStdString(ramPlayer.character));
                }
                object.insert(QStringLiteral("stars"), ramPlayer.stars);
                object.insert(QStringLiteral("coins"), ramPlayer.coins);
                if (!ramPlayer.space.empty())
                {
                    object.insert(QStringLiteral("space"), QString::fromStdString(ramPlayer.space));
                }
                break;
            }
        }

        players.append(object);
    }

    if (useStats)
    {
        for (const CoreMatchTelemetryPlayer& ramPlayer : snapshot.players)
        {
            if (!ramPlayer.active || seenSlots.contains(ramPlayer.slot))
            {
                continue;
            }
            seenSlots.insert(ramPlayer.slot);
            QJsonObject object;
            object.insert(QStringLiteral("slot"), ramPlayer.slot);
            object.insert(QStringLiteral("nickname"), ramPlayer.isCom ? QStringLiteral("COM")
                                                                      : QString::fromStdString(ramPlayer.character));
            object.insert(QStringLiteral("is_host"), false);
            object.insert(QStringLiteral("is_com"), ramPlayer.isCom);
            if (!ramPlayer.character.empty())
            {
                object.insert(QStringLiteral("character"), QString::fromStdString(ramPlayer.character));
            }
            object.insert(QStringLiteral("stars"), ramPlayer.stars);
            object.insert(QStringLiteral("coins"), ramPlayer.coins);
            if (!ramPlayer.space.empty())
            {
                object.insert(QStringLiteral("space"), QString::fromStdString(ramPlayer.space));
            }
            players.append(object);
        }
    }

    return players;
}

QJsonArray NetplaySessionDialog::analyticsBonusStars(void) const
{
    QJsonArray bonuses;
    const CoreMatchTelemetrySnapshot snapshot = CoreMatchTelemetryGetSnapshot();
    for (int index = 0; index < snapshot.bonusCount && index < 4; ++index)
    {
        const CoreMatchBonusStar& bonus = snapshot.bonuses[index];
        QJsonArray winners;
        for (int winner = 0; winner < bonus.winnerCount && winner < 4; ++winner)
        {
            winners.append(bonus.winnerSlots[winner]);
        }
        QJsonObject object;
        object.insert(QStringLiteral("kind"), QString::fromStdString(bonus.kind));
        object.insert(QStringLiteral("winner_slots"), winners);
        object.insert(QStringLiteral("stat_value"), bonus.statValue);
        bonuses.append(object);
    }
    return bonuses;
}

void NetplaySessionDialog::announceAnalyticsMatch(const QString& matchId, const QString& pageUrl)
{
    if (!this->isLocalSessionHost() || matchId.isEmpty() || pageUrl.isEmpty() || matchId == this->m_announcedMatchId)
    {
        return;
    }

    this->m_announcedMatchId = matchId;
    const QString message = QStringLiteral("Live stats: %1").arg(pageUrl);
    if (this->coordinator)
    {
        this->coordinator->sendChatMessage(message);
    }
    OnScreenDisplaySetMessage(message.toStdString(), 12);
}

void NetplaySessionDialog::setupAnalytics(void)
{
    if (!this->isLocalSessionHost() || this->m_analytics != nullptr)
    {
        return;
    }

    this->m_analytics = new Netplay::AnalyticsClient(qApp);
    connect(this->m_analytics, &Netplay::AnalyticsClient::matchReady, this,
            [this](const QString& matchId, const QString& pageUrl) {
        if (this->m_resultsMatchId.isEmpty() || !this->m_analyticsEnded)
        {
            this->m_resultsMatchId = matchId;
        }
        if (!this->m_analyticsEnded)
        {
            this->announceAnalyticsMatch(matchId, pageUrl);
        }
    });

    if (this->m_analyticsTimerId == -1)
    {
        this->m_analyticsTimerId = this->startTimer(1000);
    }
}

void NetplaySessionDialog::publishAnalyticsLobby(void)
{
    // Nothing is sent until game.started, which waits for a loaded board.
}

void NetplaySessionDialog::publishAnalyticsCheats(void)
{
    if (this->m_analytics == nullptr || !this->isLocalSessionHost())
    {
        return;
    }

    if (!this->m_analyticsLive)
    {
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("cheats"), this->analyticsCheatList());
    this->m_analytics->postEvent(QStringLiteral("cheats.updated"), payload,
                                 QUuid::createUuid().toString(QUuid::WithoutBraces));
}

void NetplaySessionDialog::publishAnalyticsGameStarted(void)
{
    if (this->m_analytics == nullptr || !this->m_analytics->isEnabled() || !this->isLocalSessionHost() ||
        this->m_analyticsLive)
    {
        return;
    }

    const QJsonObject session = this->analyticsSession();
    const CoreMatchTelemetrySnapshot snapshot = CoreMatchTelemetryGetSnapshot();
    if (!snapshot.valid || snapshot.boardName.empty())
    {
        return;
    }

    QJsonObject payload;
    payload.insert(QStringLiteral("emulator"), QStringLiteral("mupen"));
    const QString title = session.value(QStringLiteral("game_name")).toString().trimmed();
    payload.insert(QStringLiteral("game_title"),
                   !title.isEmpty() ? title : QString::fromStdString(snapshot.gameTitle));
    if (!snapshot.gameId.empty())
    {
        payload.insert(QStringLiteral("game_id"), QString::fromStdString(snapshot.gameId));
        this->m_analyticsGameIdSent = true;
    }
    const QString lobbyCode = session.value(QStringLiteral("host_code")).toString().trimmed();
    if (!lobbyCode.isEmpty())
    {
        payload.insert(QStringLiteral("lobby_code"), lobbyCode);
    }
    if (snapshot.valid && !snapshot.boardName.empty())
    {
        payload.insert(QStringLiteral("board_name"), QString::fromStdString(snapshot.boardName));
        this->m_lastBoard = QString::fromStdString(snapshot.boardName);
    }
    if (snapshot.valid)
    {
        if (snapshot.currentTurn > 0 &&
            (snapshot.maxTurns <= 0 || snapshot.currentTurn <= snapshot.maxTurns))
        {
            payload.insert(QStringLiteral("current_turn"), snapshot.currentTurn);
        }
        payload.insert(QStringLiteral("max_turns"), snapshot.maxTurns);
        this->m_lastTurn = snapshot.currentTurn;
    }
    payload.insert(QStringLiteral("players"), this->analyticsPlayers(true));
    payload.insert(QStringLiteral("cheats"), this->analyticsCheatList());

    this->m_analyticsLive = true;
    this->m_analyticsEnded = false;
    this->m_analyticsStartRequested = false;
    const auto bind = this->m_analyticsNewSession ? Netplay::AnalyticsClient::MatchBind::NewSession
                                                  : Netplay::AnalyticsClient::MatchBind::FollowCurrent;
    this->m_analyticsNewSession = false;
    this->m_analytics->postEvent(QStringLiteral("game.started"), payload,
                                 QUuid::createUuid().toString(QUuid::WithoutBraces), bind);
}

void NetplaySessionDialog::publishAnalyticsGameEnded(void)
{
    if (this->m_analytics == nullptr || !this->m_analytics->isEnabled() || !this->isLocalSessionHost() ||
        !this->m_analyticsLive || this->m_analyticsEnded)
    {
        return;
    }

    if (this->m_resultsMatchId.isEmpty())
    {
        this->m_resultsMatchId = this->m_analytics->matchId();
    }

    QJsonArray players = this->analyticsPlayers(true);
    struct Standing
    {
        int index = 0;
        int stars = 0;
        int coins = 0;
    };
    QList<Standing> standings;
    for (int index = 0; index < players.size(); ++index)
    {
        const QJsonObject player = players.at(index).toObject();
        standings.append({index, player.value(QStringLiteral("stars")).toInt(),
                          player.value(QStringLiteral("coins")).toInt()});
    }
    std::sort(standings.begin(), standings.end(), [](const Standing& left, const Standing& right) {
        if (left.stars != right.stars)
        {
            return left.stars > right.stars;
        }
        if (left.coins != right.coins)
        {
            return left.coins > right.coins;
        }
        return left.index < right.index;
    });
    int previousStars = -1;
    int previousCoins = -1;
    int place = 0;
    for (int rank = 0; rank < standings.size(); ++rank)
    {
        const Standing& standing = standings.at(rank);
        if (rank == 0 || standing.stars != previousStars || standing.coins != previousCoins)
        {
            place = rank + 1;
            previousStars = standing.stars;
            previousCoins = standing.coins;
        }
        QJsonObject player = players.at(standing.index).toObject();
        player.insert(QStringLiteral("placement"), place);
        players.replace(standing.index, player);
    }

    const CoreMatchTelemetrySnapshot snapshot = CoreMatchTelemetryGetSnapshot();
    QJsonObject payload;
    payload.insert(QStringLiteral("players"), players);
    if (snapshot.valid || snapshot.maxTurns > 0)
    {
        const int endedTurn = (snapshot.currentTurn > 0 &&
                               (snapshot.maxTurns <= 0 || snapshot.currentTurn <= snapshot.maxTurns))
                                  ? snapshot.currentTurn
                                  : snapshot.maxTurns;
        if (endedTurn > 0)
        {
            payload.insert(QStringLiteral("current_turn"), endedTurn);
        }
    }
    const QJsonArray bonuses = this->analyticsBonusStars();
    if (!bonuses.isEmpty())
    {
        payload.insert(QStringLiteral("bonus_stars"), bonuses);
    }

    this->m_analyticsEnded = true;
    this->m_analyticsLive = false;
    const QString eventId = this->m_resultsMatchId.isEmpty()
                                ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                                : this->m_resultsMatchId + QStringLiteral(":game.ended");
    this->m_analytics->postEvent(QStringLiteral("game.ended"), payload, eventId);
}

void NetplaySessionDialog::pollAnalyticsTelemetry(void)
{
    if (this->m_analytics == nullptr || !this->m_analytics->isEnabled() || !this->isLocalSessionHost())
    {
        return;
    }

    std::vector<std::uint8_t> png;
    int width = 0;
    int height = 0;
    if (CoreTakeMemoryScreenshot(png, width, height) && !png.empty())
    {
        const int scene = this->m_pendingResultScene;
        QJsonObject payload;
        payload.insert(QStringLiteral("results_image_base64"),
                       QString::fromLatin1(QByteArray(reinterpret_cast<const char*>(png.data()),
                                                     static_cast<int>(png.size()))
                                               .toBase64()));
        payload.insert(QStringLiteral("width"), width);
        payload.insert(QStringLiteral("height"), height);
        const QString matchId = !this->m_resultsMatchId.isEmpty() ? this->m_resultsMatchId
                                                                   : this->m_analytics->matchId();
        const QString eventId = matchId.isEmpty()
                                    ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                                    : matchId + QStringLiteral(":results:") + QString::number(scene);
        this->m_analytics->postEvent(
            QStringLiteral("results.image"), payload, eventId,
            matchId.isEmpty() ? Netplay::AnalyticsClient::MatchBind::FollowCurrent
                              : Netplay::AnalyticsClient::MatchBind::Explicit,
            matchId);
        if (scene >= 0)
        {
            this->m_capturedResultScenes.insert(scene);
        }
        this->m_pendingResultScene = -1;
    }

    if (!this->m_analyticsLive)
    {
        if (this->m_analyticsStartRequested)
        {
            const CoreMatchTelemetrySnapshot starting = CoreMatchTelemetryGetSnapshot();
            if (starting.valid && !starting.boardName.empty())
            {
                this->publishAnalyticsGameStarted();
            }
        }
        if (!this->m_analyticsLive)
        {
            return;
        }
    }

    const CoreMatchTelemetrySnapshot snapshot = CoreMatchTelemetryGetSnapshot();
    if (!this->m_analyticsGameIdSent && !snapshot.gameId.empty())
    {
        QJsonObject payload;
        payload.insert(QStringLiteral("emulator"), QStringLiteral("mupen"));
        payload.insert(QStringLiteral("game_id"), QString::fromStdString(snapshot.gameId));
        if (!snapshot.gameTitle.empty())
        {
            payload.insert(QStringLiteral("game_title"), QString::fromStdString(snapshot.gameTitle));
        }
        const QString lobbyCode = this->analyticsSession().value(QStringLiteral("host_code")).toString().trimmed();
        if (!lobbyCode.isEmpty())
        {
            payload.insert(QStringLiteral("lobby_code"), lobbyCode);
        }
        this->m_analyticsGameIdSent = true;
        this->m_analytics->postEvent(QStringLiteral("lobby.updated"), payload,
                                     QUuid::createUuid().toString(QUuid::WithoutBraces));
    }

    if (snapshot.onResultsScreen)
    {
        if (snapshot.resultsFrames >= 120 && snapshot.resultsScene >= 0 &&
            !this->m_capturedResultScenes.contains(snapshot.resultsScene) &&
            this->m_pendingResultScene != snapshot.resultsScene)
        {
            this->m_pendingResultScene = snapshot.resultsScene;
            CoreRequestMemoryScreenshot();
        }
        if (!this->m_analyticsEnded &&
            (this->m_capturedResultScenes.contains(snapshot.resultsScene) || snapshot.resultsFrames >= 480))
        {
            this->publishAnalyticsGameEnded();
        }
        return;
    }

    if (!snapshot.valid)
    {
        return;
    }

    const QString board = QString::fromStdString(snapshot.boardName);
    if (!board.isEmpty() && board != this->m_lastBoard)
    {
        this->m_lastBoard = board;
        QJsonObject payload;
        payload.insert(QStringLiteral("board_name"), board);
        const QString matchId = this->m_analytics->matchId();
        this->m_analytics->postEvent(QStringLiteral("board.changed"), payload,
                                     matchId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                                                       : matchId + QStringLiteral(":board:") + board);
    }

    QStringList statParts;
    const QJsonArray players = this->analyticsPlayers(true);
    for (const QJsonValue& value : players)
    {
        const QJsonObject player = value.toObject();
        statParts.append(QStringLiteral("%1|%2|%3|%4|%5")
                             .arg(player.value(QStringLiteral("slot")).toInt())
                             .arg(player.value(QStringLiteral("character")).toString())
                             .arg(player.value(QStringLiteral("stars")).toInt())
                             .arg(player.value(QStringLiteral("coins")).toInt())
                             .arg(player.value(QStringLiteral("space")).toString()));
    }
    const QString statsKey = statParts.join(QStringLiteral(";"));

    if (snapshot.currentTurn <= 0 ||
        (snapshot.maxTurns > 0 && snapshot.currentTurn > snapshot.maxTurns))
    {
        this->m_lastTurn = snapshot.currentTurn;
        this->m_lastStats = statsKey;
        return;
    }

    if (snapshot.currentTurn != this->m_lastTurn)
    {
        this->m_lastTurn = snapshot.currentTurn;
        this->m_lastStats = statsKey;
        QJsonObject payload;
        payload.insert(QStringLiteral("current_turn"), snapshot.currentTurn);
        payload.insert(QStringLiteral("max_turns"), snapshot.maxTurns);
        payload.insert(QStringLiteral("players"), players);
        const QString matchId = this->m_analytics->matchId();
        this->m_analytics->postEvent(QStringLiteral("turn.updated"), payload,
                                     matchId.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces)
                                                       : matchId + QStringLiteral(":turn:") +
                                                             QString::number(snapshot.currentTurn));
        return;
    }

    if (!statsKey.isEmpty() && statsKey != this->m_lastStats)
    {
        this->m_lastStats = statsKey;
        QJsonObject payload;
        payload.insert(QStringLiteral("current_turn"), snapshot.currentTurn);
        payload.insert(QStringLiteral("players"), players);
        this->m_analytics->postEvent(QStringLiteral("player.stats"), payload,
                                     QUuid::createUuid().toString(QUuid::WithoutBraces));
    }
}

bool NetplaySessionDialog::isLocalSessionHost(void) const
{
    QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
    const QJsonObject sessionJson = sessionDoc.object();
    if (sessionJson.value("is_hosting").toBool(false)) {
        return true;
    }

    if (this->coordinator) {
        if (this->coordinator->isHostingServer() || this->coordinator->isHost()) {
            return true;
        }
    }

    return false;
}

void NetplaySessionDialog::setLayoutWidgetsVisible(QLayout* layout, bool visible)
{
    if (!layout) {
        return;
    }

    for (int i = 0; i < layout->count(); ++i) {
        if (QLayoutItem* item = layout->itemAt(i)) {
            if (QWidget* widget = item->widget()) {
                widget->setVisible(visible);
            } else if (QLayout* childLayout = item->layout()) {
                this->setLayoutWidgetsVisible(childLayout, visible);
            }
        }
    }
}

void NetplaySessionDialog::applyHostOnlyControlsVisibility(void)
{
    const bool isHost = this->isLocalSessionHost();
    const bool canEditLobby =
        isHost && this->coordinator && !this->coordinator->isInGame();

    if (this->bufferLabel) {
        this->bufferLabel->setVisible(isHost);
    }
    if (this->bufferDelaySpinBox) {
        this->bufferDelaySpinBox->setVisible(isHost);
    }
    if (this->cheatsTreeWidget) {
        this->cheatsTreeWidget->hide();
    }

    this->playerTreeWidget->setDragEnabled(false);
    this->playerTreeWidget->setAcceptDrops(false);
    this->playerTreeWidget->setDropIndicatorShown(false);
    this->playerTreeWidget->setDragDropMode(QAbstractItemView::NoDragDrop);

    if (this->changeGamePushButton) {
        this->changeGamePushButton->setVisible(true);
        this->changeGamePushButton->setEnabled(canEditLobby);
    }
    if (this->kickPlayerPushButton) {
        this->kickPlayerPushButton->setVisible(isHost);
    }
    if (this->assignPortsPushButton) {
        this->assignPortsPushButton->setVisible(isHost);
        this->assignPortsPushButton->setEnabled(canEditLobby);
    }
    if (this->startPushButton) {
        this->startPushButton->setVisible(isHost);
    }
    if (this->cheatsPushButton) {
        this->cheatsPushButton->setVisible(isHost);
    }
    this->updateLobbyActionButtons();
}

bool NetplaySessionDialog::isHostClientId(const QString& clientId) const
{
    if (clientId.isEmpty()) {
        return false;
    }

    if (clientId == QStringLiteral("host")) {
        return true;
    }

    const QString localName = this->sessionJson.value(QStringLiteral("player_name")).toString();
    return this->isLocalSessionHost() && !localName.isEmpty() && clientId == localName;
}

void NetplaySessionDialog::updateLobbyActionButtons(void)
{
    const bool canEditLobby =
        this->isLocalSessionHost() && this->coordinator && !this->coordinator->isInGame();

    if (this->assignPortsPushButton) {
        this->assignPortsPushButton->setEnabled(canEditLobby && this->playerTreeWidget->topLevelItemCount() > 0);
    }
    if (this->changeGamePushButton) {
        this->changeGamePushButton->setEnabled(canEditLobby);
    }
    if (!this->kickPlayerPushButton) {
        return;
    }

    QTreeWidgetItem* selected = this->playerTreeWidget->currentItem();
    const QString clientId = selected ? selected->data(0, kPlayerClientIdRole).toString() : QString();
    const bool canKick = canEditLobby && selected && !this->isHostClientId(clientId);
    this->kickPlayerPushButton->setEnabled(canKick);
}

QString NetplaySessionDialog::promptMatchingRom(const QString& gameName, const QString& md5)
{
    const QString title = gameName.isEmpty() ? QStringLiteral("Open ROM")
                                             : QStringLiteral("Open %1").arg(gameName);
    const QString file = QFileDialog::getOpenFileName(
        this, title, QString(), QStringLiteral("N64 ROMs (*.n64 *.z64 *.v64 *.zip *.7z)"));
    if (file.isEmpty()) {
        return {};
    }

    if (CoreHasRomOpen() && !CoreCloseRom()) {
        QtMessageBox::Error(this, QStringLiteral("Failed to close current ROM"),
                            QString::fromStdString(CoreGetError()));
        return {};
    }

    CoreRomSettings romSettings;
    if (!CoreOpenRom(file.toStdU32String()) || !CoreGetCurrentRomSettings(romSettings)) {
        if (CoreHasRomOpen()) {
            CoreCloseRom();
        }
        QtMessageBox::Error(this, QStringLiteral("Failed to open ROM"),
                            QString::fromStdString(CoreGetError()));
        return {};
    }

    CoreCloseRom();

    const QString receivedMd5 = QString::fromStdString(romSettings.MD5);
    if (!md5.isEmpty() && md5.compare(receivedMd5, Qt::CaseInsensitive) != 0) {
        const QString details = QStringLiteral("Expected MD5: %1\nReceived MD5: %2").arg(md5, receivedMd5);
        QtMessageBox::Error(this, QStringLiteral("Incorrect ROM Selected"), details);
        return {};
    }

    return file;
}

void NetplaySessionDialog::applyLocalSessionGame(const QString& romPath, const QString& gameName,
                                                 const QString& md5)
{
    this->romFile = romPath;

    QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
    QJsonObject json = sessionDoc.object();
    json.insert(QStringLiteral("rom_path"), romPath);
    json.insert(QStringLiteral("local_md5"), md5);
    if (this->isLocalSessionHost()) {
        json.insert(QStringLiteral("game_name"), gameName);
        json.insert(QStringLiteral("gameId"), gameName);
        json.insert(QStringLiteral("md5_hash"), md5);
        json.insert(QStringLiteral("MD5"), md5);
        this->updateChangeGameButton(gameName);
        if (!gameName.isEmpty()) {
            this->setWindowTitle(gameName);
        }
    }
    this->sessionJson = json;
    this->sessionFile = QJsonDocument(json).toJson(QJsonDocument::Compact);

    if (this->gameNameLineEdit && this->isLocalSessionHost()) {
        this->gameNameLineEdit->setText(gameName);
    }

    this->updateCheatsTreeWidget();
    if (this->coordinator) {
        this->coordinator->reportLocalRomMd5(md5);
    }
    this->refreshPlayersListWidget();
}

void NetplaySessionDialog::updateChangeGameButton(const QString& gameName)
{
    if (!this->changeGamePushButton) {
        return;
    }
    this->changeGamePushButton->setText(gameName.isEmpty() ? QStringLiteral("Change Game") : gameName);
}

void NetplaySessionDialog::appendGameChangedSystemMessage(const QString& gameName)
{
    if (!this->chatPlainTextEdit) {
        return;
    }

    const QString changeMessage = QStringLiteral("Game changed to '%1'").arg(gameName);
    appendChatHtml(this->chatPlainTextEdit, 
        QStringLiteral("<i>%1</i>").arg(changeMessage.toHtmlEscaped()));
}

QString NetplaySessionDialog::expectedSessionMd5(void) const
{
    const QString md5 = this->sessionJson.value(QStringLiteral("md5_hash")).toString(
        this->sessionJson.value(QStringLiteral("MD5")).toString());
    return md5.trimmed();
}

bool NetplaySessionDialog::selectGameFromRomList(QString* romPathOut, QString* gameNameOut, QString* md5Out)
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Select a game"));
    dialog.resize(480, 360);

    auto* layout = new QVBoxLayout(&dialog);
    auto* romList = new UserInterface::Widget::CreateNetplaySessionWidget(&dialog);
    populateRomListFromBrowserDirectory(romList);
    layout->addWidget(romList);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    buttons->button(QDialogButtonBox::Ok)->setEnabled(romList->IsCurrentRomValid());
    layout->addWidget(buttons);

    connect(romList, &UserInterface::Widget::CreateNetplaySessionWidget::OnRomChanged, buttons,
            [buttons](bool valid) {
                if (QPushButton* ok = buttons->button(QDialogButtonBox::Ok)) {
                    ok->setEnabled(valid);
                }
            });
    connect(romList, &UserInterface::Widget::CreateNetplaySessionWidget::OnRomActivated, &dialog,
            &QDialog::accept);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);

    if (dialog.exec() != QDialog::Accepted) {
        return false;
    }

    NetplayRomData romData;
    if (!romList->GetCurrentRom(romData)) {
        return false;
    }

    if (romPathOut) {
        *romPathOut = romData.File;
    }
    if (gameNameOut) {
        *gameNameOut = romData.GoodName;
    }
    if (md5Out) {
        *md5Out = romData.MD5;
    }
    return true;
}

void NetplaySessionDialog::openAssignPortsDialog(void)
{
    if (!this->isLocalSessionHost() || !this->coordinator || this->coordinator->isInGame()) {
        return;
    }

    QList<Netplay::SocketIOClient::PlayerInfo> players = this->m_cachedPlayers;
    if (players.isEmpty()) {
        players = this->coordinator->getPlayerList();
    }
    if (players.isEmpty()) {
        return;
    }

    std::sort(players.begin(), players.end(),
              [](const Netplay::SocketIOClient::PlayerInfo& left,
                 const Netplay::SocketIOClient::PlayerInfo& right) {
                  return left.slot < right.slot;
              });

    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Assign Controllers"));
    dialog.setMinimumWidth(520);

    auto* root = new QVBoxLayout(&dialog);
    auto* portsLayout = new QHBoxLayout();
    QComboBox* combos[4] = {};
    for (int port = 0; port < 4; ++port) {
        auto* column = new QVBoxLayout();
        auto* portLabel = new QLabel(QStringLiteral("Port %1").arg(port + 1), &dialog);
        portLabel->setAlignment(Qt::AlignHCenter);
        QFont portFont = portLabel->font();
        portFont.setBold(true);
        portLabel->setFont(portFont);

        auto* n64Label = new QLabel(QStringLiteral("N64 Port"), &dialog);
        n64Label->setAlignment(Qt::AlignHCenter);

        auto* combo = new QComboBox(&dialog);
        combo->setMinimumWidth(110);
        combo->addItem(QStringLiteral("None"), QString());
        for (const auto& player : players) {
            const QString clientId =
                !player.clientId.isEmpty() ? player.clientId
                                           : (!player.id.isEmpty() ? player.id : player.name);
            const QString displayName =
                !player.name.isEmpty() ? player.name
                                       : (!clientId.isEmpty() ? clientId : QStringLiteral("Player"));
            combo->addItem(displayName, clientId);
        }
        combos[port] = combo;
        column->addWidget(portLabel);
        column->addWidget(n64Label);
        column->addWidget(combo);
        column->addStretch();
        portsLayout->addLayout(column);
    }
    root->addLayout(portsLayout);

    {
        QSignalBlocker blocker0(combos[0]);
        QSignalBlocker blocker1(combos[1]);
        QSignalBlocker blocker2(combos[2]);
        QSignalBlocker blocker3(combos[3]);
        for (const auto& player : players) {
            if (player.slot < 0 || player.slot >= 4) {
                continue;
            }
            const QString clientId =
                !player.clientId.isEmpty() ? player.clientId
                                           : (!player.id.isEmpty() ? player.id : player.name);
            const int index = combos[player.slot]->findData(clientId);
            if (index >= 0) {
                combos[player.slot]->setCurrentIndex(index);
            }
        }
    }

    auto enforceUnique = [combos](int changedPort) {
        const QString selectedId = combos[changedPort]->currentData().toString();
        if (selectedId.isEmpty()) {
            return;
        }
        for (int port = 0; port < 4; ++port) {
            if (port == changedPort) {
                continue;
            }
            if (combos[port]->currentData().toString() == selectedId) {
                QSignalBlocker blocker(combos[port]);
                combos[port]->setCurrentIndex(0);
            }
        }
    };

    for (int port = 0; port < 4; ++port) {
        connect(combos[port], QOverload<int>::of(&QComboBox::currentIndexChanged), &dialog,
                [enforceUnique, port](int) { enforceUnique(port); });
    }

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    root->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QSet<QString> assignedIds;
    QList<QPair<QString, int>> assignments;
    for (int port = 0; port < 4; ++port) {
        const QString clientId = combos[port]->currentData().toString();
        if (clientId.isEmpty()) {
            continue;
        }
        if (assignedIds.contains(clientId)) {
            QtMessageBox::Error(this, QStringLiteral("Assign Controller Ports"),
                                QStringLiteral("Each player can only occupy one controller port."));
            return;
        }
        assignedIds.insert(clientId);
        assignments.append({clientId, port});
    }

    for (const auto& player : players) {
        const QString clientId =
            !player.clientId.isEmpty() ? player.clientId
                                       : (!player.id.isEmpty() ? player.id : player.name);
        if (!clientId.isEmpty() && !assignedIds.contains(clientId)) {
            QtMessageBox::Error(this, QStringLiteral("Assign Controller Ports"),
                                QStringLiteral("Every player must be assigned to a controller port."));
            return;
        }
    }

    if (!this->coordinator->assignLobbySlots(assignments)) {
        QtMessageBox::Error(this, QStringLiteral("Assign Controller Ports"),
                            QStringLiteral("The server rejected the controller port assignment."));
    }
}

void NetplaySessionDialog::on_changeGamePushButton_clicked(void)
{
    if (!this->isLocalSessionHost() || !this->coordinator || this->coordinator->isInGame()) {
        return;
    }

    QString file;
    QString gameName;
    QString md5;
    if (!this->selectGameFromRomList(&file, &gameName, &md5)) {
        return;
    }

    this->applyLocalSessionGame(file, gameName, md5);
    this->coordinator->changeSessionGame(gameName, md5);
    this->publishHostSessionIndex(false);
    this->appendGameChangedSystemMessage(gameName);
}

void NetplaySessionDialog::on_kickPlayerPushButton_clicked(void)
{
    if (!this->isLocalSessionHost() || !this->coordinator || this->coordinator->isInGame()) {
        return;
    }

    QTreeWidgetItem* selected = this->playerTreeWidget->currentItem();
    if (!selected) {
        return;
    }

    const QString clientId = selected->data(0, kPlayerClientIdRole).toString();
    if (clientId.isEmpty() || this->isHostClientId(clientId)) {
        return;
    }

    this->coordinator->kickPlayer(clientId);
}

void NetplaySessionDialog::on_assignPortsPushButton_clicked(void)
{
    this->openAssignPortsDialog();
}

void NetplaySessionDialog::on_coordinator_playerKicked(const QString& reason)
{
    if (this->m_sessionShutdown) {
        return;
    }

    const QString kickedMessage = reason.isEmpty()
        ? QStringLiteral("Kicked by host")
        : reason;
    this->showMatchHudNotice(kickedMessage, QStringLiteral("#ff6666"));
    // A modal alert blocks the macOS main thread. ANGLE's present waits on that
    // thread, so the emulation thread never comes back and lockstep freezes.
    if (!CoreIsEmulationRunning()) {
        QtMessageBox::Error(this, QStringLiteral("Kicked from session"), kickedMessage);
    }
    this->reject();
}

void NetplaySessionDialog::on_coordinator_roomClosed(const QString& reason)
{
    if (this->m_sessionShutdown) {
        return;
    }

    // Local leave already tears the dialog down; ignore the echo.
    if (reason == QStringLiteral("left")) {
        return;
    }

    const QString closedMessage = reason.isEmpty()
        ? QStringLiteral("Host disconnected")
        : reason;
    this->showMatchHudNotice(closedMessage, QStringLiteral("#ff6666"));
    if (!CoreIsEmulationRunning()) {
        QtMessageBox::Error(this, QStringLiteral("Session closed"), closedMessage);
    }
    this->reject();
}

void NetplaySessionDialog::on_coordinator_sessionGameChanged(const QString& gameName, const QString& md5)
{
    if (this->isLocalSessionHost()) {
        return;
    }

    const QString localMd5 = this->sessionJson.value(QStringLiteral("local_md5")).toString();
    QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
    QJsonObject json = sessionDoc.object();
    json.insert(QStringLiteral("game_name"), gameName);
    json.insert(QStringLiteral("gameId"), gameName);
    json.insert(QStringLiteral("md5_hash"), md5);
    json.insert(QStringLiteral("MD5"), md5);
    this->sessionJson = json;
    this->sessionFile = QJsonDocument(json).toJson(QJsonDocument::Compact);
    this->updateChangeGameButton(gameName);
    if (!gameName.isEmpty()) {
        this->setWindowTitle(gameName);
    }

    if (!md5.isEmpty() && localMd5.compare(md5, Qt::CaseInsensitive) == 0 && !this->romFile.isEmpty()) {
        this->applyLocalSessionGame(this->romFile, gameName, localMd5);
    } else if (this->coordinator) {
        this->coordinator->reportLocalRomMd5(localMd5);
        this->refreshPlayersListWidget();
    }

    this->appendGameChangedSystemMessage(gameName);
}

bool NetplaySessionDialog::getCheats(std::vector<CoreCheat>& cheats, QJsonArray& cheatsArray)
{
    QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
    QJsonObject sessionJson = sessionDoc.object();

    if (sessionJson.contains(QStringLiteral("cheats")))
    {
        // Explicit (including empty) host sync must win over local enabled cheats.
        cheatsArray = sessionJson.value(QStringLiteral("cheats")).toArray();
    }
    else if (this->isLocalSessionHost())
    {
        // Host falls back to locally enabled cheats until the first sync.
        cheatsArray = buildEnabledCheatsSnapshot(this->romFile);
    }

    if (cheatsArray.isEmpty())
    {
        return true;
    }

    if (!CheatsCommon::ParseCheatJson(cheatsArray, cheats))
    {
        QString error = "Failed to parse cheats json";
        QtMessageBox::Error(this, "CheatsCommon::ParseCheatJson() Failed", error);
        return false;
    }

    return true;
}

bool NetplaySessionDialog::setCheats(const QJsonArray& cheatsArray)
{
    QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
    QJsonObject sessionJson = sessionDoc.object();

    if (sessionJson.isEmpty())
    {
        QtMessageBox::Error(this, "Cheats Error", "Failed to update cheats: invalid session data");
        return false;
    }

    sessionJson.insert("cheats", cheatsArray);
    this->sessionFile = QJsonDocument(sessionJson).toJson(QJsonDocument::Compact);
    this->romFile = sessionJson.value("rom_path").toString();
    return true;
}

bool NetplaySessionDialog::applyCheats(void)
{
    std::vector<CoreCheat> cheats;
    QJsonArray cheatsArray;

    if (!this->getCheats(cheats, cheatsArray))
    {
        return false;
    }

    if (!CoreSetNetplayCheats(cheats))
    {
        QtMessageBox::Error(this, "CoreSetNetplayCheats() Failed", QString::fromStdString(CoreGetError()));
        return false;
    }

    return true;
}

void NetplaySessionDialog::updateCheatsTreeWidget(void)
{
    std::vector<CoreCheat> cheats;
    QJsonArray cheatsArray;

    if (!this->getCheats(cheats, cheatsArray))
    {
        // always clear UI on failure
        this->cheatsTreeWidget->clear();
        return;
    }

    CheatsCommon::AddCheatsToTreeWidget(true, cheatsArray, this->romFile, cheats, this->cheatsTreeWidget, true);
}

void NetplaySessionDialog::showMatchHudNotice(const QString& message, const QString& color)
{
    appendChatHtml(this->chatPlainTextEdit, 
        QStringLiteral("<span style=\"color:%1;\"><b>%2</b></span>")
            .arg(color, message.toHtmlEscaped()));
    OnScreenDisplaySetMessage(message.toStdString(), 8);
}

void NetplaySessionDialog::announceMatchRosterChanges(
    const QList<Netplay::SocketIOClient::PlayerInfo>& previousPlayers,
    const QList<Netplay::SocketIOClient::PlayerInfo>& currentPlayers)
{
    auto identityOf = [](const Netplay::SocketIOClient::PlayerInfo& player) {
        if (!player.clientId.isEmpty()) {
            return player.clientId;
        }
        if (!player.id.isEmpty()) {
            return player.id;
        }
        return player.name;
    };
    auto labelOf = [](const Netplay::SocketIOClient::PlayerInfo& player) {
        const QString name = player.name.trimmed();
        if (!name.isEmpty()) {
            return name;
        }
        if (player.slot >= 0) {
            return QStringLiteral("Player %1").arg(player.slot + 1);
        }
        return QStringLiteral("A player");
    };

    QHash<QString, QString> previous;
    for (const auto& player : previousPlayers) {
        const QString identity = identityOf(player);
        if (!identity.isEmpty()) {
            previous.insert(identity, labelOf(player));
        }
    }
    if (previous.isEmpty()) {
        return;
    }

    QSet<QString> currentIds;
    QStringList joined;
    for (const auto& player : currentPlayers) {
        const QString identity = identityOf(player);
        if (identity.isEmpty() || currentIds.contains(identity)) {
            continue;
        }
        currentIds.insert(identity);
        if (this->m_matchDisconnectedIds.remove(identity)) {
            joined.append(labelOf(player));
        }
    }

    QStringList dropped;
    for (auto it = previous.cbegin(); it != previous.cend(); ++it) {
        if (!currentIds.contains(it.key())) {
            dropped.append(it.value());
            this->m_matchDisconnectedIds.insert(it.key());
        }
    }

    QStringList hudLines;
    if (!dropped.isEmpty()) {
        const QString message = QStringLiteral("%1 disconnected").arg(dropped.join(QStringLiteral(", ")));
        appendChatHtml(this->chatPlainTextEdit, 
            QStringLiteral("<span style=\"color:#ff6666;\"><b>%1</b></span>")
                .arg(message.toHtmlEscaped()));
        hudLines.append(message);
    }
    if (!joined.isEmpty()) {
        const QString message = QStringLiteral("%1 reconnected").arg(joined.join(QStringLiteral(", ")));
        appendChatHtml(this->chatPlainTextEdit, 
            QStringLiteral("<span style=\"color:#8fd18f;\"><b>%1</b></span>")
                .arg(message.toHtmlEscaped()));
        hudLines.append(message);
    }
    if (!hudLines.isEmpty()) {
        OnScreenDisplaySetMessage(hudLines.join("\n").toStdString(), 8);
    }
}

void NetplaySessionDialog::on_coordinator_playersUpdated(
    const QList<Netplay::SocketIOClient::PlayerInfo>& players)
{
    if (this->coordinator && this->coordinator->isInGame()) {
        this->announceMatchRosterChanges(this->m_cachedPlayers, players);
    }
    this->m_cachedPlayers = players;
    if (this->coordinator) {
        this->sessionSlot = this->coordinator->getGameSession().localSlot;
    }
    this->refreshPlayersListWidget();
    this->publishAnalyticsLobby();
}

void NetplaySessionDialog::refreshPlayersListWidget(void)
{
    QList<Netplay::SocketIOClient::PlayerInfo> players = this->m_cachedPlayers;
    if (players.isEmpty() && this->coordinator) {
        players = this->coordinator->getPlayerList();
    }

    // Deduplicate by stable client identity only. Slot-based dedup can drop a
    // real player when the server briefly has non-contiguous/stale slots.
    {
        QList<Netplay::SocketIOClient::PlayerInfo> uniquePlayers;
        QSet<QString> seenIds;
        uniquePlayers.reserve(players.size());
        for (const auto& player : players) {
            const QString identity =
                !player.clientId.isEmpty()
                    ? player.clientId
                    : (!player.id.isEmpty() ? player.id : player.name);
            if (!identity.isEmpty()) {
                if (seenIds.contains(identity)) {
                    continue;
                }
                seenIds.insert(identity);
            }
            uniquePlayers.append(player);
        }
        players = uniquePlayers;
    }

    if (this->isLocalSessionHost()) {
        bool hasHost = false;
        for (const auto& player : players) {
            if (player.clientId == QStringLiteral("host") ||
                player.id == QStringLiteral("host")) {
                hasHost = true;
                break;
            }
        }
        if (!hasHost) {
            Netplay::SocketIOClient::PlayerInfo hostPlayer;
            hostPlayer.name = this->sessionJson.value("player_name").toString("Host");
            hostPlayer.slot = this->sessionSlot >= 0 ? this->sessionSlot : 0;
            hostPlayer.clientId = QStringLiteral("host");
            hostPlayer.id = QStringLiteral("host");
            hostPlayer.isReady = true;
            hostPlayer.romMd5 = this->expectedSessionMd5();
            players.append(hostPlayer);
        }
    }

    std::sort(players.begin(), players.end(),
              [](const Netplay::SocketIOClient::PlayerInfo& left,
                 const Netplay::SocketIOClient::PlayerInfo& right) {
                  return left.slot < right.slot;
              });

    this->m_updatingPlayerList = true;
    this->playerTreeWidget->clear();

    const bool isHost = this->isLocalSessionHost();
    if (this->startPushButton) {
        this->startPushButton->setEnabled(false);
    }
    if (this->cheatsPushButton && isHost) {
        this->cheatsPushButton->setEnabled(false);
    }

    for (const auto& player : players) {
        if (player.slot < 0 || player.slot >= 4) {
            continue;
        }

        const QString displayName =
            !player.name.isEmpty()
                ? player.name
                : (!player.clientId.isEmpty()
                       ? player.clientId
                       : (!player.id.isEmpty() ? player.id : QStringLiteral("Player")));

        const int pingMs =
            this->coordinator ? this->coordinator->getPlayerPing(player.slot) : -1;
        QString playerMd5 = player.romMd5;
        if (playerMd5.isEmpty() &&
            (player.clientId == QStringLiteral("host") || player.id == QStringLiteral("host"))) {
            playerMd5 = this->expectedSessionMd5();
        }
        const QString expectedMd5 = this->expectedSessionMd5();
        const bool romMatches =
            !expectedMd5.isEmpty() && !playerMd5.isEmpty() &&
            expectedMd5.compare(playerMd5, Qt::CaseInsensitive) == 0;
        const QString statusText = romMatches ? QStringLiteral("OK") : QStringLiteral("Wrong File");

        auto* item = new QTreeWidgetItem();
        item->setText(0, displayName);
        item->setText(1, statusText);
        item->setText(2, formatPingLabel(pingMs));
        item->setText(3, QStringLiteral("P%1").arg(player.slot + 1));
        if (!romMatches) {
            item->setForeground(1, QBrush(QColor(220, 80, 80)));
        }
        item->setData(0, kPlayerClientIdRole, player.clientId.isEmpty() ? player.id : player.clientId);
        item->setData(0, kPlayerSlotRole, player.slot);
        item->setData(0, kPlayerIdRole, player.id);
        item->setData(0, kPlayerNameRole, displayName);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        this->playerTreeWidget->addTopLevelItem(item);
    }

    const bool matchBusy =
        this->coordinator &&
        (this->coordinator->isInGame() ||
         this->coordinator->isClosePending() ||
         this->coordinator->getCurrentState() == Netplay::NetplayCoordinator::StartingGame);
    if (isHost && !players.isEmpty() && this->coordinator && !matchBusy) {
        if (this->startPushButton) {
            this->startPushButton->setEnabled(true);
        }
        if (this->cheatsPushButton) {
            this->cheatsPushButton->setEnabled(true);
        }
    }

    this->m_updatingPlayerList = false;
    this->updateLobbyActionButtons();
}

bool NetplaySessionDialog::sessionPrepReadyForStart(void) const
{
    if (!this->coordinator || this->coordinator->sessionSyncEpoch() <= 0) {
        return false;
    }

    if (this->isLocalSessionHost()) {
        // Host must have applied its own synced timing before launching.
        return this->coordinator->hasAppliedCoreSettingsSync();
    }

    if (this->m_requiredSyncEpoch <= 0 ||
        this->m_appliedSaveEpoch != this->m_requiredSyncEpoch ||
        this->m_appliedSettingsEpoch != this->m_requiredSyncEpoch) {
        return false;
    }

    if (!this->m_sessionSavesApplied || !this->m_sessionCoreSettingsApplied) {
        return false;
    }

    // Never launch without host timing — local overlays desync within ~3s of play.
    return this->coordinator->hasAppliedCoreSettingsSync();
}

void NetplaySessionDialog::refreshClientSessionPrepFlags(void)
{
    if (this->isLocalSessionHost()) {
        return;
    }

    const int required = this->m_requiredSyncEpoch;
    this->m_sessionSavesApplied =
        required > 0 && this->m_appliedSaveEpoch == required;
    this->m_sessionCoreSettingsApplied =
        required > 0 && this->m_appliedSettingsEpoch == required;
}

void NetplaySessionDialog::scheduleHostSessionSyncRetries(void)
{
    if (!this->isLocalSessionHost()) {
        return;
    }

    if (this->m_hostSessionSyncRetryTimerId != -1) {
        this->killTimer(this->m_hostSessionSyncRetryTimerId);
        this->m_hostSessionSyncRetryTimerId = -1;
    }

    this->m_hostSessionSyncRetries = 0;
    this->m_hostSessionSyncRetryTimerId = this->startTimer(750);
}

void NetplaySessionDialog::tryCompletePendingGameStart(void)
{
    if (!this->m_pendingGameStart || !this->m_emulationBeginReceived) {
        return;
    }

    if (!this->sessionPrepReadyForStart()) {
        return;
    }

    this->tryStartPendingGame();
}

void NetplaySessionDialog::requestSynchronizedEmulationStart(void)
{
    if (!this->m_pendingGameStart || !this->coordinator) {
        return;
    }

    if (!this->sessionPrepReadyForStart()) {
        return;
    }

    this->coordinator->requestEmulationReadyWhenPrepared();
}

void NetplaySessionDialog::tryStartPendingGame(void)
{
    if (!this->m_pendingGameStart || !this->m_emulationBeginReceived) {
        return;
    }

    if (this->m_sessionShutdown ||
        (this->coordinator && this->coordinator->isClosePending())) {
        this->m_pendingGameStart = false;
        return;
    }

    if (!this->sessionPrepReadyForStart()) {
        return;
    }

    this->m_pendingGameStart = false;

    const QString romFile = this->romFile;
    const int selectedSlot = this->m_pendingPlayerSlot;

    if (romFile.isEmpty() || !QFileInfo::exists(romFile)) {
        QtMessageBox::Error(this, "ROM Missing", "The ROM path from this netplay session does not exist locally. Please reselect the ROM.");
        this->m_pendingGameStart = true;
        return;
    }

    if (this->m_sessionShutdown ||
        (this->coordinator && this->coordinator->isClosePending())) {
        return;
    }

    this->applyCheats();
    if (this->isLocalSessionHost())
    {
        this->m_analyticsStartRequested = true;
    }
    if (this->coordinator) {
        this->coordinator->beginEmulationSync();
    }
    emit OnPlayGame(romFile, "", 0, selectedSlot);
}

void NetplaySessionDialog::on_coordinator_gameStarted(int playerSlot, int syncEpoch)
{
    this->m_matchDisconnectedIds.clear();
    if (this->isLocalSessionHost()) {
        this->syncHostSessionState();
    }

    int selectedSlot = playerSlot;
    if (this->coordinator) {
        const int coordinatorSlot = this->coordinator->getGameSession().localSlot;
        if (coordinatorSlot >= 0) {
            selectedSlot = coordinatorSlot;
        }
    }
    if (selectedSlot < 0 && this->sessionSlot >= 0) {
        selectedSlot = this->sessionSlot;
    }
    if (selectedSlot < 0) {
        selectedSlot = 0;
    } else if (selectedSlot > 3) {
        selectedSlot = 3;
    }

    this->m_pendingGameStart = true;
    this->m_pendingPlayerSlot = selectedSlot;
    this->m_emulationBeginReceived = false;
    this->m_clientSessionPrepRetries = 0;
    this->m_hostSessionSyncRetries = 0;
    this->m_requiredSyncEpoch = syncEpoch;

    if (this->m_clientSessionPrepWatchdogTimerId != -1) {
        this->killTimer(this->m_clientSessionPrepWatchdogTimerId);
        this->m_clientSessionPrepWatchdogTimerId = -1;
    }
    if (this->m_hostSessionSyncRetryTimerId != -1) {
        this->killTimer(this->m_hostSessionSyncRetryTimerId);
        this->m_hostSessionSyncRetryTimerId = -1;
    }

    if (this->isLocalSessionHost()) {
        this->m_sessionSavesApplied = true;
        this->m_sessionCoreSettingsApplied = true;
        this->scheduleHostSessionSyncRetries();
    } else {
        // A save/settings packet from this epoch may already have landed.
        // Anything older must not count — that is the startup desync.
        this->refreshClientSessionPrepFlags();
        this->m_clientSessionPrepWatchdogTimerId = this->startTimer(3000);
    }

    // Give every peer time to receive game-started and apply session state before
    // reporting ready. The server waits for all peers, then broadcasts
    // emulation-begin so lockstep frame 0 starts together.
    constexpr int kNetplayEmulationStartDelayMs = 250;
    QTimer::singleShot(kNetplayEmulationStartDelayMs, this, [this]() {
        if (!this->m_pendingGameStart) {
            return;
        }

        this->requestSynchronizedEmulationStart();
    });
}

void NetplaySessionDialog::on_coordinator_cheatsUpdated(const QJsonArray& cheats)
{
    if (!this->setCheats(cheats))
    {
        return;
    }

    this->updateCheatsTreeWidget();

    // Always push synced cheats into core state immediately so frame 0 starts with the right set.
    this->applyCheats();
    if (this->isLocalSessionHost())
    {
        this->publishAnalyticsCheats();
    }
}

void NetplaySessionDialog::on_coordinator_saveSyncReceived(const QJsonArray& saveFiles, int syncEpoch)
{
    applyNetplaySaveSync(this->romFile, saveFiles);
    if (syncEpoch > 0) {
        this->m_appliedSaveEpoch = syncEpoch;
    }
    if (this->isLocalSessionHost()) {
        this->m_sessionSavesApplied = true;
    } else {
        this->refreshClientSessionPrepFlags();
    }
    this->requestSynchronizedEmulationStart();
    this->tryCompletePendingGameStart();
}

void NetplaySessionDialog::on_coordinator_coreSettingsSyncReceived(const QJsonObject& coreSettings)
{
    QString mismatch;
    if (!localPluginsMatchHostSync(coreSettings, this->expectedSessionMd5(), &mismatch)) {
        this->m_sessionCoreSettingsApplied = false;
        appendChatHtml(this->chatPlainTextEdit, 
            QStringLiteral("<span style=\"color:#ff6666;\"><b>Cannot start:</b> %1. "
                           "Match the host RSP/GFX plugins, then rejoin.</span>")
                .arg(mismatch.toHtmlEscaped()));
        QtMessageBox::Error(
            this,
            QStringLiteral("Netplay plugin mismatch"),
            mismatch + QStringLiteral("\nMatch the host's RSP and video plugins before starting."));
        return;
    }

    const int syncEpoch = coreSettings.value(QStringLiteral("syncEpoch")).toInt(0);
    if (syncEpoch > 0) {
        this->m_appliedSettingsEpoch = syncEpoch;
    }
    if (this->isLocalSessionHost()) {
        this->m_sessionCoreSettingsApplied = true;
    } else {
        this->refreshClientSessionPrepFlags();
    }
    this->requestSynchronizedEmulationStart();
    this->tryCompletePendingGameStart();
}

void NetplaySessionDialog::syncHostSessionState(void)
{
    if (!this->coordinator || !this->isLocalSessionHost())
    {
        return;
    }

    // Prefer session JSON (including an empty list) so lobby cheat/option
    // changes survive start. Fall back to locally enabled cheats until the
    // first explicit sync.
    std::vector<CoreCheat> cheats;
    QJsonArray hostCheats;
    if (!this->getCheats(cheats, hostCheats))
    {
        qWarning() << "NetplaySessionDialog: Failed to read host cheat snapshot for sync";
        hostCheats = buildEnabledCheatsSnapshot(this->romFile);
    }
    if (!this->setCheats(hostCheats))
    {
        qWarning() << "NetplaySessionDialog: Failed to store host cheat snapshot for sync";
    }
    this->applyCheats();
    this->coordinator->sendCheatsUpdate(hostCheats);

    // Capture host saves first, then apply the same wipe/write the clients will:
    // leftover GoodName/MD5 files and 0-byte stubs must not survive only on the host.
    const QJsonArray saveFiles = buildSaveSyncFiles(this->romFile);
    applyNetplaySaveSync(this->romFile, saveFiles);
    this->m_sessionSavesApplied = true;
    this->coordinator->sendSaveSync(saveFiles);

    const QJsonObject coreSettings = buildCoreSettingsSyncPayload(this->romFile);
    CoreNetplaySyncSettings hostSyncSettings;
    if (CoreBuildNetplaySyncSettings(this->romFile.toStdU32String(), hostSyncSettings))
    {
        CoreSetNetplaySyncSettings(hostSyncSettings);
    }
    this->coordinator->sendCoreSettingsSync(coreSettings);
}

void NetplaySessionDialog::publishHostSessionIndex(bool started)
{
    if (!this->indexClient || !this->isLocalSessionHost()) {
        return;
    }

    QJsonDocument sessionDoc = QJsonDocument::fromJson(this->sessionFile.toUtf8());
    QJsonObject sessionJson = sessionDoc.object();
    if (sessionJson.isEmpty()) {
        return;
    }

    const auto players = this->coordinator ? this->coordinator->getPlayerList()
                                           : QList<Netplay::SocketIOClient::PlayerInfo>();
    QJsonArray playersArray;
    for (const auto& player : players) {
        QJsonObject playerObj;
        playerObj["playerId"] = player.id;
        playerObj["name"] = player.name;
        playerObj["slotIndex"] = player.slot;
        playerObj["isReady"] = player.isReady;
        playerObj["isSpectator"] = player.isSpectator;
        playersArray.append(playerObj);
    }

    if (playersArray.isEmpty()) {
        QJsonObject hostPlayer;
        hostPlayer["name"] = sessionJson.value("player_name").toString("Host");
        hostPlayer["slotIndex"] = 0;
        playersArray.append(hostPlayer);
    }

    const int playerCount = playersArray.size();
    const int maxPlayers = 4;

    sessionJson["started"] = started;
    sessionJson["player_count"] = playerCount;
    sessionJson["max_players"] = maxPlayers;
    sessionJson["lobby_size"] = QString("%1/%2").arg(playerCount).arg(maxPlayers);
    sessionJson["players"] = playersArray;

    const QString playerName = sessionJson.value("player_name").toString(
        sessionJson.value("room_name").toString("Host"));
    if (!playerName.isEmpty()) {
        sessionJson["host_name"] = playerName;
        if (sessionJson.value("room_name").toString().isEmpty()) {
            sessionJson["room_name"] = playerName;
        }
    }

    this->sessionJson = sessionJson;
    this->sessionFile = QJsonDocument(sessionJson).toJson(QJsonDocument::Compact);

    const QString hostCode = sessionJson.value("host_code").toString();
    if (hostCode.isEmpty()) {
        return;
    }

    if (!sessionJson.value(QStringLiteral("show_in_browser")).toBool(true)) {
        return;
    }

    const bool useNat = sessionJson.value(QStringLiteral("use_nat_traversal")).toBool(false);
    if (!useNat) {
        QString connectAddress;
        int connectPort = 0;
        if (!Netplay::sessionConnectEndpoint(sessionJson, &connectAddress, &connectPort)) {
            const QString publicAddress = sessionJson.value(QStringLiteral("public_address")).toString();
            if (!Netplay::isUsableConnectAddress(publicAddress)) {
                return;
            }
            sessionJson.insert(QStringLiteral("connect_address"), publicAddress);
            this->sessionJson = sessionJson;
            this->sessionFile = QJsonDocument(sessionJson).toJson(QJsonDocument::Compact);
        }
    }

    const QByteArray payload =
        QJsonDocument(Netplay::sessionIndexPublishObject(sessionJson)).toJson(QJsonDocument::Compact);
    this->indexClient->publishSession(hostCode, payload);
}

void NetplaySessionDialog::on_coordinator_chatMessageReceived(const QString& playerName, const QString& message)
{
    if (message.startsWith(QStringLiteral("Buffer changed to ")) ||
        message.startsWith(QStringLiteral("Game changed to "))) {
        appendChatHtml(this->chatPlainTextEdit, 
            QStringLiteral("<i>%1</i>").arg(message.toHtmlEscaped()));
        if (message.startsWith(QStringLiteral("Buffer changed to ")) &&
            CoreSettingsGetBoolValue(SettingsID::GUI_OnScreenDisplayNetplayBufferAlerts)) {
            OnScreenDisplaySetMessage(message.toStdString());
        }
        return;
    }

    if (message.startsWith(QStringLiteral("Desync detected: "))) {
        const QString reason = message.mid(QStringLiteral("Desync detected: ").size());
        appendChatHtml(this->chatPlainTextEdit, 
            QStringLiteral("<span style=\"color:#ff6666;\"><b>Desync detected:</b> %1 (%2)</span>")
                .arg(reason.toHtmlEscaped(), playerName.toHtmlEscaped()));
        if (CoreSettingsGetBoolValue(SettingsID::GUI_OnScreenDisplayNetplayDesyncAlerts)) {
            OnScreenDisplaySetMessage(message.toStdString());
        }
        return;
    }

    const QString displayMessage = playerName + ": " + message;
    resetChatTextColor(this->chatPlainTextEdit);
    this->chatPlainTextEdit->appendPlainText(displayMessage);
    if (CoreSettingsGetBoolValue(SettingsID::GUI_OnScreenDisplayNetplayChatMessages)) {
        OnScreenDisplaySetMessage(displayMessage.toStdString());
    }
}

void NetplaySessionDialog::on_coordinator_motdReceived(const QString& message)
{
    QString motdMessage = "<b>MOTD:</b> " + message;
    appendChatHtml(this->chatPlainTextEdit, motdMessage);
    this->chatPlainTextEdit->setTextInteractionFlags(Qt::TextBrowserInteraction);
}

void NetplaySessionDialog::on_chatLineEdit_textChanged(const QString& text)
{
    this->sendPushButton->setEnabled(!text.startsWith(' ') && !text.trimmed().isEmpty() && text.size() <= 256);
    this->sendPushButton->setDefault(this->sendPushButton->isEnabled());
}

void NetplaySessionDialog::on_sendPushButton_clicked(void)
{
    QString message = this->chatLineEdit->text();
    this->coordinator->sendChatMessage(message);
    this->chatLineEdit->clear();
}

void NetplaySessionDialog::openInputConfiguration(void)
{
    if (this->romFile.isEmpty() || !QFileInfo::exists(this->romFile))
    {
        QMessageBox::warning(this, tr("Configure Input"), tr("No ROM is available for this session."));
        return;
    }

    // Always open the local Player 1 tab. Netplay remaps that profile to the
    // assigned N64 slot; showing Player 2/3/4 looks unplugged (None).
    CoreSetInputConfigInitialTab(0);

    if (!CorePluginsOpenROMConfig(CorePluginType::Input, this, this->romFile.toStdU32String()))
    {
        QMessageBox::warning(this, tr("Configure Input"), QString::fromStdString(CoreGetError()));
    }
}

void NetplaySessionDialog::on_copyRoomIdPushButton_clicked(void)
{
    if (!this->publicIpLineEdit) {
        return;
    }
    const QString text = this->publicIpLineEdit->text().trimmed();
    if (text.isEmpty() || text == QStringLiteral("Resolving...")) {
        return;
    }
    if (QClipboard* clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(text);
    }
}

void NetplaySessionDialog::on_startPushButton_clicked(void)
{
    this->accept();
}

void NetplaySessionDialog::on_quitPushButton_clicked(void)
{
    if (!this->beginLeaveNetplay()) {
        return;
    }
    this->reject();
}

void NetplaySessionDialog::on_cheatsPushButton_clicked(void)
{
    std::vector<CoreCheat> cheats;
    QJsonArray cheatsArray;
    this->getCheats(cheats, cheatsArray);

    Dialog::CheatsDialog dialog(this, this->romFile, true, cheatsArray);
    if (dialog.exec() == QDialog::Accepted)
    {
        if (!this->setCheats(dialog.GetJson()))
        {
            return;
        }

        this->updateCheatsTreeWidget();
        this->coordinator->sendCheatsUpdate(dialog.GetJson());
        this->publishAnalyticsCheats();
    }
}

void NetplaySessionDialog::on_askCloseGameForAll(void)
{
    if (this->m_sessionShutdown) {
        return;
    }

    this->m_closePromptNeeded = true;
    this->showMatchHudNotice(
        QStringLiteral("The game stopped. Close it for every player before starting another."),
        QStringLiteral("#ffaa44"));
    this->maybePromptCloseGameForAll();
}

void NetplaySessionDialog::on_closingGameForAll(void)
{
    this->m_pendingGameStart = false;
    this->m_emulationBeginReceived = false;
    this->showMatchHudNotice(
        QStringLiteral("Closing the game for everyone."),
        QStringLiteral("#ffaa44"));
    this->refreshPlayersListWidget();
}

void NetplaySessionDialog::on_lobbyReadyForNextMatch(void)
{
    this->m_pendingGameStart = false;
    this->m_emulationBeginReceived = false;
    this->m_closePromptNeeded = false;
    this->showMatchHudNotice(
        QStringLiteral("Everyone has closed. The host can start another game."),
        QStringLiteral("#8fd18f"));
    this->refreshPlayersListWidget();
    this->m_analyticsLive = false;
    this->m_analyticsEnded = false;
    this->m_analyticsGameIdSent = false;
    this->m_analyticsNewSession = true;
    this->m_analyticsStartRequested = false;
    this->m_lastLobbyPayload.clear();
    this->m_lastBoard.clear();
    this->m_lastStats.clear();
    this->m_lastTurn = -1;
    this->m_capturedResultScenes.clear();
    this->m_pendingResultScene = -1;
    this->m_resultsMatchId.clear();
    this->m_announcedMatchId.clear();
}

void NetplaySessionDialog::on_localMatchEmulationStopped(void)
{
    if (this->m_sessionShutdown) {
        return;
    }

    if (!this->m_analyticsLive)
    {
        this->m_analyticsStartRequested = false;
    }
    this->publishAnalyticsGameEnded();
    this->maybePromptCloseGameForAll();
}

void NetplaySessionDialog::maybePromptCloseGameForAll(void)
{
    if (this->m_sessionShutdown) {
        return;
    }

    if (!this->m_closePromptNeeded || !this->isLocalSessionHost() || !this->coordinator) {
        return;
    }

    if (this->coordinator->isClosePending() || this->m_closePromptBox) {
        return;
    }

    this->m_closePromptNeeded = false;

    const bool gameRunning = CoreIsEmulationRunning() || CoreIsEmulationPaused();
    auto* box = new QMessageBox(this);
    box->setIcon(QMessageBox::Question);
    box->setWindowTitle(QStringLiteral("Close game"));
    box->setText(gameRunning
                     ? QStringLiteral("Close this game for every player?")
                     : QStringLiteral("This game stopped. Close it for every player?"));
    box->setInformativeText(
        QStringLiteral("You can start another match after everyone has closed."));
    box->setStandardButtons(QMessageBox::Yes | QMessageBox::No);
    box->setDefaultButton(QMessageBox::Yes);
    // Non-modal so a running match keeps pumping input until the host answers.
    box->setWindowModality(Qt::NonModal);
    box->setWindowFlag(Qt::WindowStaysOnTopHint, true);
    this->m_closePromptBox = box;

    connect(box, &QDialog::finished, this, [this, box](int result) {
        if (this->m_closePromptBox == box) {
            this->m_closePromptBox = nullptr;
        }
        box->deleteLater();
        if (this->m_sessionShutdown || !this->coordinator) {
            return;
        }
        if (result == QMessageBox::Yes) {
            this->coordinator->closeGameForEveryone();
            return;
        }

        this->showMatchHudNotice(
            QStringLiteral("The match stays up until you close it for everyone. Press Start to ask again."),
            QStringLiteral("#ffaa44"));
    });
    box->show();
    box->raise();
    box->activateWindow();
}

void NetplaySessionDialog::accept()
{
    if (!this->isLocalSessionHost())
    {
        return;
    }

    if (this->coordinator && this->coordinator->isRoomMatchActive()) {
        if (this->coordinator->isClosePending()) {
            this->showMatchHudNotice(
                QStringLiteral("Waiting for every player to close the game."),
                QStringLiteral("#ffaa44"));
            return;
        }

        this->m_closePromptNeeded = true;
        this->maybePromptCloseGameForAll();
        return;
    }

    if (this->startPushButton) {
        this->startPushButton->setEnabled(false);
    }
    if (this->cheatsPushButton) {
        this->cheatsPushButton->setEnabled(false);
    }

    // New generation so a lobby-era save snapshot cannot satisfy the start gate.
    this->coordinator->armSessionSyncEpoch();
    this->syncHostSessionState();

    // Let save-sync reach clients before game-started.
    QTimer::singleShot(200, this, [this]() {
        if (this->coordinator) {
            this->coordinator->startGame();
        }
    });

    // Keep session dialog open while game starts, per netplay UX.
}

void NetplaySessionDialog::reject(void)
{
    this->shutdownSession();
    QDialog::reject();
}

void NetplaySessionDialog::closeEvent(QCloseEvent* event)
{
    if (!this->beginLeaveNetplay()) {
        event->ignore();
        return;
    }

    this->shutdownSession();
    QDialog::closeEvent(event);
}

void NetplaySessionDialog::showEvent(QShowEvent* event)
{
    QDialog::showEvent(event);
    this->applyHostOnlyControlsVisibility();
    if (this->isLocalSessionHost()) {
        this->updateCheatsTreeWidget();
    }
}

void NetplaySessionDialog::timerEvent(QTimerEvent* event)
{
    if (event->timerId() == this->m_analyticsTimerId) {
        this->pollAnalyticsTelemetry();
        return;
    }

    if (event->timerId() == this->m_hostSessionSyncRetryTimerId) {
        if (!this->m_pendingGameStart || !this->isLocalSessionHost() || this->m_emulationBeginReceived) {
            this->killTimer(this->m_hostSessionSyncRetryTimerId);
            this->m_hostSessionSyncRetryTimerId = -1;
            return;
        }

        ++this->m_hostSessionSyncRetries;
        if (this->coordinator) {
            this->coordinator->rebroadcastSessionSync();
        }

        // A few retries covers late joiners / dropped UDP signaling packets.
        if (this->m_hostSessionSyncRetries >= 6) {
            this->killTimer(this->m_hostSessionSyncRetryTimerId);
            this->m_hostSessionSyncRetryTimerId = -1;
        }
        return;
    }

    if (event->timerId() == this->m_clientSessionPrepWatchdogTimerId) {
        if (!this->m_pendingGameStart || this->isLocalSessionHost()) {
            this->killTimer(this->m_clientSessionPrepWatchdogTimerId);
            this->m_clientSessionPrepWatchdogTimerId = -1;
            return;
        }

        // Never invent "sync applied" — launching with local EEPROM/timing is what
        // produced the reciprocal state-hash desyncs at frames 540/720/900.
        if (this->sessionPrepReadyForStart()) {
            this->killTimer(this->m_clientSessionPrepWatchdogTimerId);
            this->m_clientSessionPrepWatchdogTimerId = -1;
            this->requestSynchronizedEmulationStart();
            this->tryCompletePendingGameStart();
            return;
        }

        ++this->m_clientSessionPrepRetries;
        qWarning() << "NetplaySessionDialog: Still waiting for host save/core sync"
                   << "(saves=" << this->m_sessionSavesApplied
                   << "settings=" << this->m_sessionCoreSettingsApplied
                   << "coreApplied=" << (this->coordinator && this->coordinator->hasAppliedCoreSettingsSync())
                   << ") retry" << this->m_clientSessionPrepRetries;

        if (this->m_clientSessionPrepRetries >= 10) {
            this->killTimer(this->m_clientSessionPrepWatchdogTimerId);
            this->m_clientSessionPrepWatchdogTimerId = -1;
            appendChatHtml(this->chatPlainTextEdit, 
                QStringLiteral("<span style=\"color:#ff6666;\"><b>Netplay:</b> Timed out waiting for "
                               "host save/settings sync. Do not start — leave and rejoin.</span>"));
            return;
        }

        // Keep polling; host rebroadcasts on its own retry timer.
        return;
    }

    QDialog::timerEvent(event);
}


// Slot: Enable chat input when connected
void NetplaySessionDialog::on_netplay_connected()
{
    this->chatLineEdit->setEnabled(true);
    this->sendPushButton->setEnabled(!this->chatLineEdit->text().isEmpty());
}

// Slot: Disable chat input when disconnected
void NetplaySessionDialog::on_netplay_disconnected()
{
    this->chatLineEdit->setEnabled(false);
    this->sendPushButton->setEnabled(false);

    if (this->m_sessionShutdown) {
        return;
    }

    this->showMatchHudNotice(QStringLiteral("You disconnected from the match"),
                             QStringLiteral("#ff6666"));
    if (!CoreIsEmulationRunning()) {
        QtMessageBox::Error(this, QStringLiteral("Disconnected"),
                            QStringLiteral("Lost connection to the netplay session."));
    }
    this->reject();
}

void NetplaySessionDialog::on_coordinator_stateChanged(Netplay::NetplayCoordinator::State state)
{
    const bool active = (state == Netplay::NetplayCoordinator::Connected ||
                         state == Netplay::NetplayCoordinator::InLobby ||
                         state == Netplay::NetplayCoordinator::InGame);
    this->chatLineEdit->setEnabled(active);
    this->sendPushButton->setEnabled(active && !this->chatLineEdit->text().isEmpty());
    this->publishHostSessionIndex(state == Netplay::NetplayCoordinator::InGame);
    this->applyHostOnlyControlsVisibility();

    if (state == Netplay::NetplayCoordinator::InGame) {
        // Prefer game focus; chat remains usable via click. Do not move focus to
        // the main window chrome — Emulation_Started already focuses the render
        // widget for netplay.
        this->chatLineEdit->clearFocus();
        if (this->bufferDelaySpinBox) {
            this->bufferDelaySpinBox->clearFocus();
        }
        if (this->playerTreeWidget) {
            this->playerTreeWidget->clearFocus();
        }
        if (QWidget* parentWindow = this->parentWidget()) {
            parentWindow->raise();
            parentWindow->activateWindow();
        }
    }
}

bool NetplaySessionDialog::isKeyboardCaptureWidget(QWidget* widget) const
{
    if (widget == nullptr) {
        return false;
    }

    if (widget == this->chatLineEdit ||
        qobject_cast<QLineEdit*>(widget) != nullptr ||
        qobject_cast<QTextEdit*>(widget) != nullptr ||
        qobject_cast<QPlainTextEdit*>(widget) != nullptr ||
        qobject_cast<QAbstractSpinBox*>(widget) != nullptr ||
        qobject_cast<QComboBox*>(widget) != nullptr) {
        return true;
    }

    // Editable combo boxes focus an internal line edit.
    if (widget->parentWidget() != nullptr &&
        qobject_cast<QComboBox*>(widget->parentWidget()) != nullptr) {
        return true;
    }

    return false;
}

bool NetplaySessionDialog::eventFilter(QObject* object, QEvent* event)
{
    const bool isKeyEvent =
        event->type() == QEvent::KeyPress ||
        event->type() == QEvent::KeyRelease ||
        event->type() == QEvent::ShortcutOverride;

    if (!isKeyEvent) {
        return QDialog::eventFilter(object, event);
    }

    auto* keyEvent = static_cast<QKeyEvent*>(event);
    // OSD uses Alt as a configure modifier; do not let that (or this dialog's
    // ShortcutOverride consume) block Alt+Enter / the configured fullscreen bind.
    if (isFullscreenToggleKey(keyEvent)) {
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (event->type() == QEvent::KeyPress &&
            !keyEvent->isAutoRepeat() &&
            CoreIsEmulationRunning()) {
            CoreToggleFullscreen();
        }
        return true;
    }

    // Netplay keeps this dialog open; always forward keys to the core while
    // embedded netplay is active unless the user is typing in chat/settings.
    if (CoreIsEmbeddedNetplayActive()) {
        QWidget* focusWidget = QApplication::focusWidget();
        if (this->isKeyboardCaptureWidget(focusWidget)) {
            return QDialog::eventFilter(object, event);
        }

        if (keyEvent->isAutoRepeat() && event->type() == QEvent::KeyRelease) {
            return true;
        }

        const int key = Utilities::QtKeyToSdl3Key(keyEvent->key());
        const int mod = Utilities::QtModKeyToSdl3ModKey(keyEvent->modifiers());

        if (event->type() == QEvent::KeyRelease) {
            CoreSetKeyUp(key, mod);
        } else {
            // KeyPress and ShortcutOverride both count as pressed.
            CoreSetKeyDown(key, mod);
        }

        // Consume when this dialog (or a non-text child) has focus so the list
        // widget etc. does not eat keys. When the game window has focus, still
        // inject into the core above, but let MainWindow's filter run too.
        if (focusWidget != nullptr && this->isAncestorOf(focusWidget)) {
            return true;
        }
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        return false;
    }

    if (!CoreIsEmulationRunning()) {
        return QDialog::eventFilter(object, event);
    }

    // Only intercept keys while this dialog (or one of its children) holds focus.
    // MainWindow's own EventFilter already handles the render window path.
    QWidget* focusWidget = QApplication::focusWidget();
    if (focusWidget == nullptr || !this->isAncestorOf(focusWidget)) {
        if (QApplication::activeWindow() != this) {
            return QDialog::eventFilter(object, event);
        }
    }

    if (this->isKeyboardCaptureWidget(focusWidget)) {
        return QDialog::eventFilter(object, event);
    }

    const int key = Utilities::QtKeyToSdl3Key(keyEvent->key());
    const int mod = Utilities::QtModKeyToSdl3ModKey(keyEvent->modifiers());

    if (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride) {
        CoreSetKeyDown(key, mod);
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
        }
    } else if (event->type() == QEvent::KeyRelease) {
        CoreSetKeyUp(key, mod);
    }

    return true;
}