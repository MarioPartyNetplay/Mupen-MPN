/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef NETPLAYSESSIONDIALOG_HPP
#define NETPLAYSESSIONDIALOG_HPP

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QDialog>
#include <QList>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QPair>
#include <memory>

class QEventLoop;
class QMessageBox;

#include <QCloseEvent>
#include <QEvent>

#include <QNetworkAccessManager>

#include <RMG-Core/Cheats.hpp>
#include "Netplay/AnalyticsClient.hpp"
#include "Netplay/NetplayCoordinator.hpp"
#include "Netplay/NetplayHostRegistry.hpp"
#include "Netplay/NetplayIndexClient.hpp"

#include "ui_NetplaySessionDialog.h"

namespace UserInterface
{
namespace Dialog
{
class NetplaySessionDialog : public QDialog, private Ui::NetplaySessionDialog
{
    Q_OBJECT

public:
    NetplaySessionDialog(QWidget *parent, Netplay::NetplayCoordinator* coordinator, QString sessionFile);
    ~NetplaySessionDialog(void);

    void shutdownSession();
    bool isSessionShutdown() const;
    void notifyEmulationFullyStopped();

private:
    bool netplayExitNeedsConfirmation() const;
    bool beginLeaveNetplay();
    void showLeaveNetplayConfirmation();
    void stopLocalEmulationForExit();
    QString sessionFile;
    QJsonObject sessionJson;
    QString romFile;
    int sessionSlot = -1;
    Netplay::NetplayCoordinator* coordinator;
    std::unique_ptr<Netplay::NetplayHostRegistry> hostRegistry;
    std::unique_ptr<Netplay::NetplayIndexClient> indexClient;
    QNetworkAccessManager networkManager;
    QString publicIpAddress;

    bool m_sessionShutdown = false;
    bool m_pendingGameStart = false;
    bool m_emulationBeginReceived = false;
    bool m_sessionSavesApplied = false;
    bool m_sessionCoreSettingsApplied = false;
    int m_requiredSyncEpoch = 0;
    int m_appliedSaveEpoch = 0;
    int m_appliedSettingsEpoch = 0;
    int m_pendingPlayerSlot = 0;
    int m_lastDisplayedBufferDelay = -1;
    int m_clientSessionPrepWatchdogTimerId = -1;
    int m_clientSessionPrepRetries = 0;
    int m_hostSessionSyncRetryTimerId = -1;
    int m_hostSessionSyncRetries = 0;

    QList<Netplay::SocketIOClient::PlayerInfo> m_cachedPlayers;
    QSet<QString> m_matchDisconnectedIds;
    QStringList m_publishedSessionPlayerIds;
    bool m_updatingPlayerList = false;
    bool m_closePromptNeeded = false;
    QEventLoop* m_emulationStopLoop = nullptr;
    QPointer<QMessageBox> m_leavePromptBox;
    QPointer<QMessageBox> m_closePromptBox;

    Netplay::AnalyticsClient* m_analytics = nullptr;
    int m_analyticsTimerId = -1;
    bool m_analyticsLive = false;
    bool m_analyticsEnded = false;
    bool m_analyticsGameIdSent = false;
    bool m_analyticsNewSession = false;
    bool m_analyticsStartRequested = false;
    QByteArray m_lastLobbyPayload;
    QString m_announcedMatchId;
    QString m_resultsMatchId;
    QString m_lastBoard;
    QString m_lastStats;
    int m_lastTurn = -1;
    QSet<int> m_capturedResultScenes;
    int m_pendingResultScene = -1;

    void syncHostSessionState(void);
    void beginHostBrowserRegistration(uint16_t hostingPort, bool listInBrowser);
    void updateConnectInfoDisplay(void);
    void fetchPublicIpAddress(void);
    void publishHostSessionIndex(bool started);
    void refreshPlayersListWidget(void);
    void tryStartPendingGame(void);
    void tryCompletePendingGameStart(void);
    void requestSynchronizedEmulationStart(void);
    bool sessionPrepReadyForStart(void) const;
    void scheduleHostSessionSyncRetries(void);
    bool getCheats(std::vector<CoreCheat>& cheats, QJsonArray& cheatsArray);
    bool setCheats(const QJsonArray& cheatsArray);
    bool applyCheats(void);
    void updateCheatsTreeWidget(void);
    bool isLocalSessionHost(void) const;
    void applyHostOnlyControlsVisibility(void);
    void updateLobbyActionButtons(void);
    void setLayoutWidgetsVisible(QLayout* layout, bool visible);
    void openInputConfiguration(void);
    void openAssignPortsDialog(void);
    bool selectGameFromRomList(QString* romPathOut, QString* gameNameOut, QString* md5Out);
    QString promptMatchingRom(const QString& gameName, const QString& md5);
    void applyLocalSessionGame(const QString& romPath, const QString& gameName, const QString& md5);
    void updateChangeGameButton(const QString& gameName);
    void appendGameChangedSystemMessage(const QString& gameName);
    QString expectedSessionMd5(void) const;
    bool isHostClientId(const QString& clientId) const;
    void setupAnalytics(void);
    void publishAnalyticsLobby(void);
    void publishAnalyticsCheats(void);
    void publishAnalyticsGameStarted(void);
    void publishAnalyticsGameEnded(void);
    void pollAnalyticsTelemetry(void);
    QJsonObject analyticsSession(void) const;
    QJsonArray analyticsCheatList(void) const;
    QJsonArray analyticsPlayers(bool includeStats) const;
    QJsonArray analyticsBonusStars(void) const;
    void announceAnalyticsMatch(const QString& matchId, const QString& pageUrl);

private slots:
    void on_netplay_connected();
    void on_netplay_disconnected();
    void on_coordinator_stateChanged(Netplay::NetplayCoordinator::State state);
    void on_coordinator_playersUpdated(const QList<Netplay::SocketIOClient::PlayerInfo>& players);
    void showMatchHudNotice(const QString& message, const QString& color);
    void announceMatchRosterChanges(const QList<Netplay::SocketIOClient::PlayerInfo>& previousPlayers,
                                    const QList<Netplay::SocketIOClient::PlayerInfo>& currentPlayers);
    void on_coordinator_gameStarted(int playerSlot, int syncEpoch);
    void on_askCloseGameForAll(void);
    void on_closingGameForAll(void);
    void on_lobbyReadyForNextMatch(void);
    void on_localMatchEmulationStopped(void);
    void maybePromptCloseGameForAll(void);
    void on_coordinator_cheatsUpdated(const QJsonArray& cheats);
    void on_coordinator_saveSyncReceived(const QJsonArray& saveFiles, int syncEpoch);
    void refreshClientSessionPrepFlags(void);
    void on_coordinator_coreSettingsSyncReceived(const QJsonObject& coreSettings);
    void on_coordinator_chatMessageReceived(const QString& playerName, const QString& message);
    void on_coordinator_motdReceived(const QString& message);
    void on_chatLineEdit_textChanged(const QString& text);
    void on_sendPushButton_clicked(void);
    void on_changeGamePushButton_clicked(void);
    void on_kickPlayerPushButton_clicked(void);
    void on_assignPortsPushButton_clicked(void);
    void on_copyRoomIdPushButton_clicked(void);
    void on_startPushButton_clicked(void);
    void on_quitPushButton_clicked(void);
    void on_cheatsPushButton_clicked(void);
    void on_coordinator_playerKicked(const QString& reason);
    void on_coordinator_roomClosed(const QString& reason);
    void on_coordinator_sessionGameChanged(const QString& gameName, const QString& md5);
    void accept(void) Q_DECL_OVERRIDE;
    void reject(void) Q_DECL_OVERRIDE;

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void timerEvent(QTimerEvent* event) override;
    bool eventFilter(QObject* object, QEvent* event) override;

private:
    bool isKeyboardCaptureWidget(QWidget* widget) const;

  signals:
    void OnPlayGame(QString file, QString address, int port, int player);
};
} // namespace Dialog
} // namespace UserInterface

#endif // NETPLAYSESSIONDIALOG_HPP
