/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 * Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 */
#ifndef ANALYTICSCLIENT_HPP
#define ANALYTICSCLIENT_HPP

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

class QNetworkAccessManager;
class QTimer;

namespace UserInterface::Netplay {

/**
 * Host-only client for the MPN Analytics ingest API.
 * Events are sent in order. Retries keep the same event_id.
 */
class AnalyticsClient : public QObject {
    Q_OBJECT

public:
    enum class MatchBind {
        FollowCurrent,
        Explicit,
        NewSession
    };

    explicit AnalyticsClient(QObject* parent = nullptr);

    bool isEnabled() const;
    QString matchId() const;
    QString pageUrlFor(const QString& matchId) const;

    void postEvent(const QString& type, const QJsonObject& payload, const QString& eventId,
                   MatchBind bind = MatchBind::FollowCurrent, const QString& explicitMatchId = QString());

    /** Stop accepting work and delete this object once the queue drains. */
    void shutdown();

signals:
    void matchReady(const QString& matchId, const QString& pageUrl);
    void eventSettled(const QString& type, bool ok);

private:
    struct QueuedEvent {
        QString type;
        QString eventId;
        QJsonObject payload;
        MatchBind bind = MatchBind::FollowCurrent;
        QString explicitMatchId;
        int attempt = 0;
    };

    bool eventNeedsMatchId(const QString& type) const;
    void pump();
    void sendHead();
    void finishHead(bool ok, const QString& responseMatchId);
    void scheduleRetry();

    QNetworkAccessManager* m_network = nullptr;
    QTimer* m_retryTimer = nullptr;
    QList<QueuedEvent> m_queue;
    bool m_busy = false;
    bool m_enabled = true;
    bool m_closing = false;
    QString m_baseUrl;
    QString m_token;
    QString m_matchId;
};

} // namespace UserInterface::Netplay

#endif // ANALYTICSCLIENT_HPP
