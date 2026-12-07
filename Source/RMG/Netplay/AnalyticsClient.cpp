/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 * Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 */
#include "AnalyticsClient.hpp"
#include "AnalyticsBuildConfig.hpp"

#include <QDateTime>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

namespace UserInterface::Netplay {

namespace
{
bool env_disables_analytics(const QByteArray& value)
{
    const QByteArray lowered = value.trimmed().toLower();
    return lowered == "0" || lowered == "off" || lowered == "false" || lowered == "no";
}
} // namespace

AnalyticsClient::AnalyticsClient(QObject* parent)
    : QObject(parent)
    , m_network(new QNetworkAccessManager(this))
    , m_retryTimer(new QTimer(this))
{
    const QByteArray disabled = qgetenv("MPN_ANALYTICS");
    if (env_disables_analytics(disabled))
    {
        m_enabled = false;
    }

    m_baseUrl = QString::fromUtf8(qgetenv("MPN_ANALYTICS_URL")).trimmed();
    if (m_baseUrl.isEmpty())
    {
        m_baseUrl = QString::fromUtf8(MPN_ANALYTICS_URL_DEFAULT);
    }
    while (m_baseUrl.endsWith(QLatin1Char('/')))
    {
        m_baseUrl.chop(1);
    }

    m_token = QString::fromUtf8(qgetenv("MPN_ANALYTICS_TOKEN")).trimmed();
    if (m_token.isEmpty())
    {
        m_token = QString::fromUtf8(qgetenv("MPN_INGEST_TOKEN")).trimmed();
    }
    if (m_token.isEmpty())
    {
        m_token = QString::fromUtf8(MPN_ANALYTICS_TOKEN_DEFAULT);
    }
    if (m_token.isEmpty())
    {
        m_enabled = false;
    }

    m_retryTimer->setSingleShot(true);
    connect(m_retryTimer, &QTimer::timeout, this, [this]() {
        m_busy = false;
        this->pump();
    });
}

bool AnalyticsClient::isEnabled() const
{
    return m_enabled;
}

QString AnalyticsClient::matchId() const
{
    return m_matchId;
}

QString AnalyticsClient::pageUrlFor(const QString& matchId) const
{
    if (matchId.isEmpty())
    {
        return {};
    }
    return m_baseUrl + QStringLiteral("/matches/") + matchId + QStringLiteral("/");
}

void AnalyticsClient::postEvent(const QString& type, const QJsonObject& payload, const QString& eventId,
                                MatchBind bind, const QString& explicitMatchId)
{
    if (!m_enabled || m_closing || type.isEmpty())
    {
        return;
    }

    QueuedEvent event;
    event.type = type;
    event.eventId = eventId;
    event.payload = payload;
    event.bind = bind;
    event.explicitMatchId = explicitMatchId;
    m_queue.append(event);
    this->pump();
}

void AnalyticsClient::shutdown()
{
    m_closing = true;
    if (!m_busy && m_queue.isEmpty())
    {
        this->deleteLater();
    }
}

bool AnalyticsClient::eventNeedsMatchId(const QString& type) const
{
    return type != QStringLiteral("lobby.updated") && type != QStringLiteral("game.started");
}

void AnalyticsClient::pump()
{
    if (!m_enabled || m_busy || m_queue.isEmpty() || m_retryTimer->isActive())
    {
        if (m_closing && !m_busy && m_queue.isEmpty())
        {
            this->deleteLater();
        }
        return;
    }

    const QueuedEvent& head = m_queue.first();
    if (head.bind == MatchBind::FollowCurrent && eventNeedsMatchId(head.type) && m_matchId.isEmpty())
    {
        return;
    }
    if (head.bind == MatchBind::Explicit && head.explicitMatchId.isEmpty())
    {
        this->finishHead(false, QString());
        return;
    }

    this->sendHead();
}

void AnalyticsClient::sendHead()
{
    QueuedEvent& head = m_queue.first();
    QString matchId;
    if (head.bind == MatchBind::Explicit)
    {
        matchId = head.explicitMatchId;
    }
    else if (head.bind == MatchBind::FollowCurrent)
    {
        matchId = m_matchId;
    }

    QJsonObject envelope;
    envelope.insert(QStringLiteral("type"), head.type);
    envelope.insert(QStringLiteral("emulator"), QStringLiteral("mupen"));
    envelope.insert(QStringLiteral("client_ts"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    if (!head.eventId.isEmpty())
    {
        envelope.insert(QStringLiteral("event_id"), head.eventId);
    }
    if (!matchId.isEmpty())
    {
        envelope.insert(QStringLiteral("match_id"), matchId);
    }
    envelope.insert(QStringLiteral("payload"), head.payload);

    QNetworkRequest request(QUrl(m_baseUrl + QStringLiteral("/api/v1/events")));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", QByteArray("Bearer ") + m_token.toUtf8());
    request.setTransferTimeout(20000);

    m_busy = true;
    const QByteArray body = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
    QNetworkReply* reply = m_network->post(request, body);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool networkOk = reply->error() == QNetworkReply::NoError;
        const QByteArray raw = reply->readAll();
        reply->deleteLater();

        QString responseMatchId;
        const QJsonObject json = QJsonDocument::fromJson(raw).object();
        if (json.contains(QStringLiteral("match_id")))
        {
            responseMatchId = json.value(QStringLiteral("match_id")).toString();
        }

        const bool retryable = !networkOk && status != 400 && status != 401 && status != 403 && status != 404;
        if (!networkOk && retryable && !m_queue.isEmpty() && m_queue.first().attempt < 6)
        {
            this->scheduleRetry();
            return;
        }

        if (networkOk && !responseMatchId.isEmpty())
        {
            m_matchId = responseMatchId;
        }
        this->finishHead(networkOk, networkOk ? responseMatchId : QString());
    });
}

void AnalyticsClient::finishHead(bool ok, const QString& responseMatchId)
{
    if (m_queue.isEmpty())
    {
        m_busy = false;
        this->pump();
        return;
    }

    const QString type = m_queue.takeFirst().type;
    m_busy = false;
    emit eventSettled(type, ok);
    if (ok && !responseMatchId.isEmpty() && type != QStringLiteral("game.ended"))
    {
        emit matchReady(responseMatchId, this->pageUrlFor(responseMatchId));
    }
    this->pump();
}

void AnalyticsClient::scheduleRetry()
{
    if (m_queue.isEmpty())
    {
        m_busy = false;
        return;
    }

    QueuedEvent& head = m_queue.first();
    ++head.attempt;
    const int delayMs = qMin(15000, 500 * (1 << qMin(head.attempt, 5)));
    m_retryTimer->start(delayMs);
}

} // namespace UserInterface::Netplay
