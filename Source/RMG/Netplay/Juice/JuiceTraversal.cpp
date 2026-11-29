/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 * Copyright (C) 2020-2026 Rosalie Wanders <rosalie@mailbox.org>
 */
#include "JuiceTraversal.hpp"

#include "Netplay/NetplayProtocol.hpp"
#include "Netplay/WebRTC/TurnCredentialClient.hpp"

#include <juice/juice.h>

#include <QDateTime>
#include <QDebug>
#include <QHostInfo>
#include <QNetworkDatagram>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QVector>

#include <atomic>
#include <functional>
#include <vector>

namespace UserInterface::Netplay {

namespace {

constexpr int kGatherTimeoutMs = 20000;
constexpr int kRelayAnswerWaitMs = 20000;
constexpr int kIceConnectTimeoutMs = 20000;
constexpr int kLookupIntervalMs = 200;
constexpr int kLookupGiveUpMs = 1500;
constexpr int kOfferIntervalMs = 250;
constexpr int kAnswerPollMs = 250;
constexpr int kListIntervalMs = 250;
constexpr int kAnswerRepublishGapMs = 250;
constexpr int kAckedAnswerRefreshMs = 2000;
constexpr int kPingIntervalMs = 1000;
constexpr int kServerSilenceFailMs = 8000;
constexpr int kTurnWaitMs = 8000;
constexpr int kMaxTurnServers = 2;
constexpr int kTickIntervalMs = 50;
constexpr int kEarlyGatherPublishMs = 400;

QByteArray g_resolvedStunIpv4;

bool isIpv4Literal(const QString& host)
{
    QHostAddress address;
    return address.setAddress(host) && address.protocol() == QAbstractSocket::IPv4Protocol;
}

void beginStunResolve(QObject* context)
{
    const QString host = stunServerHost();
    if (isIpv4Literal(host)) {
        g_resolvedStunIpv4 = host.toUtf8();
        return;
    }
    if (!g_resolvedStunIpv4.isEmpty() || context == nullptr) {
        return;
    }

    QHostInfo::lookupHost(host, context, [host](const QHostInfo& info) {
        if (!g_resolvedStunIpv4.isEmpty()) {
            return;
        }
        if (info.error() != QHostInfo::NoError) {
            qWarning() << "JuiceTraversal: STUN resolve failed for" << host << info.errorString();
            return;
        }
        for (const QHostAddress& resolved : info.addresses()) {
            if (resolved.protocol() == QAbstractSocket::IPv4Protocol) {
                g_resolvedStunIpv4 = resolved.toString().toUtf8();
                qInfo() << "JuiceTraversal: STUN server is" << resolved.toString() << "port"
                        << stunServerPort();
                return;
            }
        }
        qWarning() << "JuiceTraversal: no IPv4 address for STUN host" << host;
    });
}

qint64 monotonicMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

struct ResolvedIce {
    QByteArray stunHost;
    uint16_t stunPort = 0;
    struct Turn {
        QByteArray host;
        QByteArray username;
        QByteArray password;
        uint16_t port = 0;
    };
    QVector<Turn> turns;
};

bool iceSdpHasRelay(const QByteArray& sdp)
{
    return sdp.contains("typ relay");
}

bool isLinkLocalHostCandidate(const QByteArray& line)
{
    if (!line.startsWith("a=candidate:") || !line.contains(" typ host")) {
        return false;
    }

    const QList<QByteArray> fields = line.split(' ');
    if (fields.size() < 6) {
        return false;
    }

    const QByteArray address = fields.at(4).trimmed().toLower();
    if (address.startsWith("169.254.")) {
        return true;
    }

    // fe80::/10 covers fe80:: through febf::.
    return address.startsWith("fe8") || address.startsWith("fe9") || address.startsWith("fea") ||
           address.startsWith("feb");
}

QByteArray signalSdp(const QByteArray& sdp)
{
    QByteArray out;
    int start = 0;
    while (start < sdp.size()) {
        int end = sdp.indexOf('\n', start);
        if (end < 0) {
            end = sdp.size();
        }
        QByteArray line = sdp.mid(start, end - start);
        const bool cr = line.endsWith('\r');
        if (cr) {
            line.chop(1);
        }
        if (!isLinkLocalHostCandidate(line)) {
            out += line;
            if (cr) {
                out += '\r';
            }
            if (end < sdp.size()) {
                out += '\n';
            }
        }
        if (end >= sdp.size()) {
            break;
        }
        start = end + 1;
    }
    return out;
}

QList<QByteArray> candidateLines(const QByteArray& sdp)
{
    QList<QByteArray> lines;
    int start = 0;
    while (start < sdp.size()) {
        int end = sdp.indexOf('\n', start);
        if (end < 0) {
            end = sdp.size();
        }
        QByteArray line = sdp.mid(start, end - start);
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        if (line.startsWith("a=candidate:")) {
            lines.push_back(line);
        }
        if (end >= sdp.size()) {
            break;
        }
        start = end + 1;
    }
    return lines;
}

QByteArray iceUfrag(const QByteArray& sdp)
{
    const QByteArray marker("a=ice-ufrag:");
    const int at = sdp.indexOf(marker);
    if (at < 0) {
        return {};
    }
    int end = sdp.indexOf('\n', at);
    if (end < 0) {
        end = sdp.size();
    }
    QByteArray ufrag = sdp.mid(at + marker.size(), end - (at + marker.size()));
    if (ufrag.endsWith('\r')) {
        ufrag.chop(1);
    }
    return ufrag.trimmed();
}

bool turnRelayAvailable()
{
    TurnCredentialClient& iceClient = TurnCredentialClient::instance();
    if (!iceClient.isConfigured()) {
        return false;
    }
    if (!iceClient.hasFreshCredentials()) {
        iceClient.prefetch();
        return false;
    }
    return !iceClient.turnServers().empty();
}

ResolvedIce resolveIceServers(bool includeTurn)
{
    ResolvedIce ice;
    if (includeTurn) {
        for (const rtc::IceServer& server : buildIceServers()) {
            if (server.hostname.empty() || server.port == 0) {
                continue;
            }
            if (server.type == rtc::IceServer::Type::Stun) {
                if (ice.stunHost.isEmpty()) {
                    ice.stunHost = QByteArray::fromStdString(server.hostname);
                    ice.stunPort = static_cast<uint16_t>(server.port);
                }
                continue;
            }
            if (ice.turns.size() >= kMaxTurnServers || server.username.empty() || server.password.empty()) {
                continue;
            }
            ResolvedIce::Turn turn;
            turn.host = QByteArray::fromStdString(server.hostname);
            turn.username = QByteArray::fromStdString(server.username);
            turn.password = QByteArray::fromStdString(server.password);
            turn.port = static_cast<uint16_t>(server.port);
            ice.turns.push_back(std::move(turn));
        }
    }

    if (ice.stunHost.isEmpty()) {
        const QString configured = stunServerHost();
        if (!g_resolvedStunIpv4.isEmpty()) {
            ice.stunHost = g_resolvedStunIpv4;
            ice.stunPort = stunServerPort();
        } else if (isIpv4Literal(configured)) {
            ice.stunHost = configured.toUtf8();
            ice.stunPort = stunServerPort();
        } else {
            qInfo() << "JuiceTraversal: STUN hostname is not resolved yet; gathering host candidates only";
        }
    }
    return ice;
}

void installJuiceLogHandler()
{
    static bool installed = false;
    if (installed) {
        return;
    }
    installed = true;
    juice_set_log_level(JUICE_LOG_LEVEL_INFO);
    juice_set_log_handler([](juice_log_level_t level, const char* message) {
        if (message == nullptr) {
            return;
        }
        if (level >= JUICE_LOG_LEVEL_WARN) {
            qWarning() << "libjuice:" << message;
        } else {
            qInfo() << "libjuice:" << message;
        }
    });
}

QString makeJoinerId()
{
    const quint32 value = QRandomGenerator::global()->generate();
    return QStringLiteral("%1").arg(value, 8, 16, QLatin1Char('0')).right(8).toLower();
}

bool isJoinerId(const QString& id)
{
    static const QRegularExpression pattern(QStringLiteral("^[0-9a-f]{8}$"));
    return pattern.match(id).hasMatch();
}

} // namespace

class JuiceTraversal::JuicePeer : public QObject {
public:
    enum class Role {
        Joiner,
        Host,
    };

    JuicePeer(Role role, quint16 signalingPort, QObject* parent)
        : QObject(parent)
        , m_role(role)
        , m_signalingPort(signalingPort)
    {
    }

    ~JuicePeer() override
    {
        detach();
        if (m_agent != nullptr) {
            juice_agent_t* agent = m_agent;
            m_agent = nullptr;
            juice_destroy(agent);
        }
    }

    void detach()
    {
        m_alive.store(false);
        onLocalDescription = {};
        onConnected = {};
        onFailed = {};
    }

    bool start(const QByteArray& remoteSdp, bool useTurn)
    {
        installJuiceLogHandler();
        m_useTurn = useTurn;
        const ResolvedIce ice = resolveIceServers(useTurn);

        std::vector<juice_turn_server_t> turnServers;
        turnServers.reserve(static_cast<size_t>(ice.turns.size()));
        for (const ResolvedIce::Turn& turn : ice.turns) {
            juice_turn_server_t server{};
            server.host = turn.host.constData();
            server.username = turn.username.constData();
            server.password = turn.password.constData();
            server.port = turn.port;
            turnServers.push_back(server);
        }

        juice_config_t config{};
        config.concurrency_mode = JUICE_CONCURRENCY_MODE_THREAD;
        if (!ice.stunHost.isEmpty() && ice.stunPort != 0) {
            config.stun_server_host = ice.stunHost.constData();
            config.stun_server_port = ice.stunPort;
        }
        if (!turnServers.empty()) {
            config.turn_servers = turnServers.data();
            config.turn_servers_count = static_cast<int>(turnServers.size());
        }
        config.cb_state_changed = &JuicePeer::onStateChanged;
        config.cb_candidate = &JuicePeer::onCandidate;
        config.cb_gathering_done = &JuicePeer::onGatheringDone;
        config.cb_recv = &JuicePeer::onRecv;
        config.user_ptr = this;

        m_agent = juice_create(&config);
        if (m_agent == nullptr) {
            fail(QStringLiteral("Failed to create libjuice ICE agent"));
            return false;
        }

        if (useTurn && !ice.turns.isEmpty()) {
            qInfo() << "libjuice gathering direct candidates and" << ice.turns.size() << "TURN server(s)";
        } else {
            qInfo() << "libjuice gathering STUN/direct candidates only";
        }

        m_pendingRemote = remoteSdp;

        if (juice_gather_candidates(m_agent) != 0) {
            fail(QStringLiteral("Failed to gather ICE candidates"));
            return false;
        }
        tryApplyRemote();
        scheduleLocalDescriptionPublish();
        return true;
    }

    bool isLinked() const { return m_linked; }
    QByteArray remoteUfrag() const { return m_remoteUfrag; }

    void applyRemoteDescription(const QByteArray& sdp)
    {
        if (sdp.isEmpty() || m_failed) {
            return;
        }
        if (m_agent == nullptr) {
            m_pendingRemote = sdp;
            return;
        }

        const QByteArray remote = signalSdp(sdp);
        if (remote.isEmpty() || remote == m_appliedRemoteSdp) {
            return;
        }

        const QByteArray ufrag = iceUfrag(remote);
        if (m_remoteApplied && !m_remoteUfrag.isEmpty() && !ufrag.isEmpty() && ufrag != m_remoteUfrag) {
            fail(QStringLiteral("Remote ICE description changed session"));
            return;
        }

        if (m_remoteApplied && candidateLines(remote).size() < m_remoteCandidates.size() &&
            !remote.contains("a=end-of-candidates")) {
            return;
        }

        if (!m_remoteApplied) {
            if (juice_set_remote_description(m_agent, remote.constData()) != 0) {
                fail(QStringLiteral("Failed to apply remote ICE description"));
                return;
            }
            m_remoteApplied = true;
            m_appliedRemoteSdp = remote;
            m_remoteUfrag = ufrag;
            m_remoteGatheringDone = remote.contains("a=end-of-candidates");
            for (const QByteArray& line : candidateLines(remote)) {
                m_remoteCandidates.insert(line);
            }
            m_pendingRemote.clear();
            return;
        }

        // libjuice ignores a second full description with the same ufrag, so
        // candidates that arrive later have to be added one by one.
        for (const QByteArray& line : candidateLines(remote)) {
            if (m_remoteCandidates.contains(line)) {
                continue;
            }
            if (m_remoteGatheringDone) {
                qWarning() << "JuicePeer: remote gathering already finished, dropping" << line;
                break;
            }
            if (juice_add_remote_candidate(m_agent, line.constData()) != 0) {
                qWarning() << "JuicePeer: failed to add remote candidate" << line;
                continue;
            }
            m_remoteCandidates.insert(line);
        }
        if (!m_remoteGatheringDone && remote.contains("a=end-of-candidates")) {
            juice_set_remote_gathering_done(m_agent);
            m_remoteGatheringDone = true;
        }
        m_appliedRemoteSdp = remote;
        m_pendingRemote.clear();
    }

    std::function<void(const QByteArray&)> onLocalDescription;
    std::function<void(quint16)> onConnected;
    std::function<void(const QString&)> onFailed;

private:
    void fail(const QString& reason)
    {
        if (m_failed) {
            return;
        }
        m_failed = true;
        qWarning() << "JuicePeer:" << reason;
        if (onFailed) {
            onFailed(reason);
        }
    }

    void tryApplyRemote()
    {
        if (m_agent == nullptr || m_pendingRemote.isEmpty()) {
            return;
        }
        const QByteArray pending = m_pendingRemote;
        m_pendingRemote.clear();
        applyRemoteDescription(pending);
    }

    void scheduleLocalDescriptionPublish()
    {
        if (!m_alive.load() || m_failed || m_publishScheduled) {
            return;
        }
        m_publishScheduled = true;
        QTimer::singleShot(kEarlyGatherPublishMs, this, [this]() {
            m_publishScheduled = false;
            if (m_alive.load()) {
                publishLocalDescription(false);
            }
        });
    }

    void publishLocalDescription(bool gatheringDone)
    {
        if (!m_alive.load() || m_agent == nullptr || m_failed) {
            return;
        }
        char sdp[JUICE_MAX_SDP_STRING_LEN];
        if (juice_get_local_description(m_agent, sdp, sizeof(sdp)) != 0) {
            if (gatheringDone) {
                fail(QStringLiteral("Failed to read local ICE description"));
            }
            return;
        }

        QByteArray snapshot = signalSdp(QByteArray(sdp));
        if (!snapshot.contains("a=candidate:")) {
            if (gatheringDone) {
                fail(QStringLiteral("ICE gathering produced no candidates"));
            }
            return;
        }
        // Hold the first description until a relay is present, or until gathering
        // finishes without one. The first packet is the only one an older client
        // will use, and it still needs a relay candidate.
        if (m_lastPublishedSdp.isEmpty() && m_useTurn && !gatheringDone && !iceSdpHasRelay(snapshot)) {
            return;
        }
        if (snapshot == m_lastPublishedSdp) {
            tryApplyRemote();
            return;
        }
        if (gatheringDone && m_useTurn && !iceSdpHasRelay(snapshot)) {
            qWarning() << "JuicePeer: TURN did not allocate a relay; publishing direct candidates";
        }
        m_lastPublishedSdp = snapshot;
        if (onLocalDescription) {
            onLocalDescription(snapshot);
        }
        tryApplyRemote();
    }

    void handleGatheringDone()
    {
        publishLocalDescription(true);
    }

    void handleState(juice_state_t state)
    {
        if (!m_alive.load()) {
            return;
        }
        qInfo() << "libjuice state" << juice_state_to_string(state);
        if (state == JUICE_STATE_FAILED) {
            fail(QStringLiteral("ICE connection failed"));
            return;
        }
        if (state != JUICE_STATE_CONNECTED && state != JUICE_STATE_COMPLETED) {
            return;
        }
        if (m_linked) {
            return;
        }
        m_linked = true;

        char localAddress[JUICE_MAX_ADDRESS_STRING_LEN];
        char remoteAddress[JUICE_MAX_ADDRESS_STRING_LEN];
        if (juice_get_selected_addresses(m_agent, localAddress, sizeof(localAddress), remoteAddress,
                                         sizeof(remoteAddress)) == 0) {
            qInfo() << "libjuice selected" << localAddress << "->" << remoteAddress;
        }

        char localCandidate[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
        char remoteCandidate[JUICE_MAX_CANDIDATE_SDP_STRING_LEN];
        if (juice_get_selected_candidates(m_agent, localCandidate, sizeof(localCandidate), remoteCandidate,
                                          sizeof(remoteCandidate)) == 0) {
            const QByteArray localSdp(localCandidate);
            const QByteArray remoteSdp(remoteCandidate);
            const bool usedRelay = iceSdpHasRelay(localSdp) || iceSdpHasRelay(remoteSdp);
            qInfo() << "libjuice candidates" << localCandidate << "->" << remoteCandidate;
            qInfo() << "libjuice path" << (usedRelay ? "TURN relay" : "direct/STUN")
                    << (m_useTurn ? "(TURN was available)" : "(TURN not gathered)");
        }

        if (!m_proxy.bind(QHostAddress::LocalHost, 0, QUdpSocket::DontShareAddress)) {
            fail(QStringLiteral("Failed to bind NAT traversal proxy: %1").arg(m_proxy.errorString()));
            return;
        }
        connect(&m_proxy, &QUdpSocket::readyRead, this, [this]() { readProxy(); });

        if (m_role == Role::Joiner && onConnected) {
            onConnected(m_proxy.localPort());
        }
    }

    void readProxy()
    {
        if (m_agent == nullptr || !m_linked) {
            return;
        }
        while (m_proxy.hasPendingDatagrams()) {
            const QNetworkDatagram datagram = m_proxy.receiveDatagram();
            if (m_role == Role::Joiner && datagram.senderPort() > 0) {
                m_enetPort = static_cast<quint16>(datagram.senderPort());
            }
            const QByteArray payload = datagram.data();
            if (payload.isEmpty()) {
                continue;
            }
            const int result = juice_send(m_agent, payload.constData(), static_cast<size_t>(payload.size()));
            if (result == JUICE_ERR_TOO_LARGE) {
                qWarning() << "JuicePeer: dropped oversized signaling datagram" << payload.size();
            }
        }
    }

    void forwardFromJuice(const QByteArray& payload)
    {
        if (!m_linked || payload.isEmpty()) {
            return;
        }
        if (m_role == Role::Host) {
            if (m_signalingPort == 0) {
                return;
            }
            m_proxy.writeDatagram(payload, QHostAddress::LocalHost, m_signalingPort);
            return;
        }
        if (m_enetPort == 0) {
            return;
        }
        m_proxy.writeDatagram(payload, QHostAddress::LocalHost, m_enetPort);
    }

    static void onStateChanged(juice_agent_t*, juice_state_t state, void* user)
    {
        auto* peer = static_cast<JuicePeer*>(user);
        if (peer == nullptr || !peer->m_alive.load()) {
            return;
        }
        QTimer::singleShot(0, peer, [peer, state]() {
            if (peer->m_alive.load()) {
                peer->handleState(state);
            }
        });
    }

    static void onCandidate(juice_agent_t*, const char*, void* user)
    {
        auto* peer = static_cast<JuicePeer*>(user);
        if (peer == nullptr || !peer->m_alive.load()) {
            return;
        }
        QTimer::singleShot(0, peer, [peer]() {
            if (peer->m_alive.load()) {
                peer->scheduleLocalDescriptionPublish();
            }
        });
    }

    static void onGatheringDone(juice_agent_t*, void* user)
    {
        auto* peer = static_cast<JuicePeer*>(user);
        if (peer == nullptr || !peer->m_alive.load()) {
            return;
        }
        QTimer::singleShot(0, peer, [peer]() {
            if (peer->m_alive.load()) {
                peer->handleGatheringDone();
            }
        });
    }

    static void onRecv(juice_agent_t*, const char* data, size_t size, void* user)
    {
        auto* peer = static_cast<JuicePeer*>(user);
        if (peer == nullptr || !peer->m_alive.load() || data == nullptr || size == 0) {
            return;
        }
        const QByteArray payload(data, static_cast<int>(size));
        QTimer::singleShot(0, peer, [peer, payload]() {
            if (peer->m_alive.load()) {
                peer->forwardFromJuice(payload);
            }
        });
    }

    Role m_role = Role::Joiner;
    bool m_useTurn = false;
    quint16 m_signalingPort = 0;
    quint16 m_enetPort = 0;
    juice_agent_t* m_agent = nullptr;
    QUdpSocket m_proxy;
    QByteArray m_pendingRemote;
    QByteArray m_appliedRemoteSdp;
    QByteArray m_remoteUfrag;
    QByteArray m_lastPublishedSdp;
    QSet<QByteArray> m_remoteCandidates;
    bool m_publishScheduled = false;
    bool m_remoteApplied = false;
    bool m_remoteGatheringDone = false;
    bool m_linked = false;
    bool m_failed = false;
    std::atomic<bool> m_alive{true};
};

JuiceTraversal::JuiceTraversal(QObject* parent)
    : QObject(parent)
{
    connect(&m_socket, &QUdpSocket::readyRead, this, &JuiceTraversal::onReadyRead);
    connect(&m_timer, &QTimer::timeout, this, &JuiceTraversal::onTick);
    m_timer.setInterval(kTickIntervalMs);
    resolveServerAsync();
    beginStunResolve(this);
}

JuiceTraversal::~JuiceTraversal()
{
    stopHosting();
    cancelJoin();
}

void JuiceTraversal::startHosting(const QString& hostCode, quint16 signalingPort)
{
    const QString normalized = normalizeTraversalCode(hostCode);
    if (normalized.isEmpty() || signalingPort == 0) {
        return;
    }
    if (m_hosting && m_hostCode == normalized && m_signalingPort == signalingPort) {
        return;
    }

    stopHosting();
    m_hosting = true;
    m_hostCode = normalized;
    m_signalingPort = signalingPort;
    m_nextListMs = 0;
    m_nextPingMs = 0;
    m_deferredOffers.clear();
    m_deferredOfferDeadlineMs = 0;
    TurnCredentialClient::instance().prefetch();
    resolveServerAsync();
    beginStunResolve(this);
    if (!m_timer.isActive()) {
        m_timer.start();
    }
    qInfo() << "NAT traversal is running for" << m_hostCode
            << "— watching joiners and answering through the relay";
    onTick();
}

void JuiceTraversal::stopHosting()
{
    if (!m_hosting && m_hostPeers.isEmpty()) {
        return;
    }

    const QStringList joinerIds = m_hostPeers.keys();
    for (const QString& joinerId : joinerIds) {
        deleteKey(offerKey(m_hostCode, joinerId));
        deleteKey(answerKey(m_hostCode, joinerId));
        if (JuicePeer* peer = m_hostPeers.take(joinerId)) {
            peer->detach();
            peer->deleteLater();
        }
    }
    m_pendingAnswers.clear();
    m_deferredOffers.clear();
    m_deferredOfferDeadlineMs = 0;
    m_hosting = false;
    m_hostCode.clear();
    m_signalingPort = 0;
    if (!m_joining) {
        m_timer.stop();
    }
}

bool JuiceTraversal::isHosting() const
{
    return m_hosting;
}

void JuiceTraversal::joinHost(const QString& hostCode)
{
    const QString normalized = normalizeTraversalCode(hostCode);
    if (normalized.isEmpty()) {
        failJoin(QStringLiteral("Invalid host code"));
        return;
    }

    cancelJoin();
    m_joining = true;
    m_joinReady = false;
    m_joinFinished = false;
    m_offerGathered = false;
    m_answerApplied = false;
    m_localOffer.clear();
    m_joinProxyPort = 0;
    m_joinCode = normalized;
    m_joinerId = makeJoinerId();
    m_offerAcked = false;
    m_hostLookupOk = false;
    m_joinDeadlineMs = monotonicMs() + kGatherTimeoutMs;
    m_turnWaitDeadlineMs = 0;
    m_nextOfferMs = 0;
    m_nextAnswerPollMs = 0;
    m_nextLookupMs = 0;
    m_lookupDeadlineMs = 0;
    m_nextPingMs = 0;
    m_firstPingMs = 0;
    m_lastPongMs = 0;
    m_lastProgress.clear();

    TurnCredentialClient::instance().prefetch();
    resolveServerAsync();
    beginStunResolve(this);
    setJoinProgress(QStringLiteral("Checking the host code…"));
    if (!m_timer.isActive()) {
        m_timer.start();
    }
    qInfo() << "NAT traversal is running for" << m_joinCode << "as" << m_joinerId
            << "— direct candidates and TURN, host code is checked first";
    onTick();
}

void JuiceTraversal::cancelJoin()
{
    ++m_failureToken;
    if (m_joining && !m_joinerId.isEmpty() && !m_joinCode.isEmpty()) {
        deleteKey(offerKey(m_joinCode, m_joinerId));
        deleteKey(answerKey(m_joinCode, m_joinerId));
    }
    resetJoin();
    if (!m_hosting) {
        m_timer.stop();
    }
}

bool JuiceTraversal::isJoinReady() const
{
    return m_joinReady;
}

quint16 JuiceTraversal::joinProxyPort() const
{
    return m_joinProxyPort;
}

void JuiceTraversal::onTick()
{
    const qint64 now = monotonicMs();

    if ((m_hosting || m_joining) && (m_nextPingMs == 0 || now >= m_nextPingMs)) {
        sendPing();
        m_nextPingMs = now + kPingIntervalMs;
    }

    if (m_hosting) {
        if (m_nextListMs == 0 || now >= m_nextListMs) {
            const QByteArray prefix = QByteArray("ice/") + m_hostCode.toUtf8() + "/";
            sendIndex(QByteArray(kNetplayIndexProtocol) + "|LIST|" + prefix);
            m_nextListMs = now + kListIntervalMs;
        }
        for (auto it = m_pendingAnswers.begin(); it != m_pendingAnswers.end(); ++it) {
            if (it->sdp.isEmpty() || !m_hostPeers.contains(it.key())) {
                continue;
            }
            if (it->nextPublishMs != 0 && now < it->nextPublishMs) {
                continue;
            }
            publishValue(answerKey(m_hostCode, it.key()), it->sdp);
            it->nextPublishMs = now + (it->acked ? kAckedAnswerRefreshMs : kAnswerRepublishGapMs);
        }
        if (!m_deferredOffers.isEmpty()) {
            if (turnRelayReady()) {
                const QHash<QString, QByteArray> offers = m_deferredOffers;
                m_deferredOffers.clear();
                m_deferredOfferDeadlineMs = 0;
                for (auto it = offers.cbegin(); it != offers.cend(); ++it) {
                    acceptOffer(it.key(), it.value());
                }
            } else if (m_deferredOfferDeadlineMs > 0 && now >= m_deferredOfferDeadlineMs) {
                qWarning() << "NAT traversal answering" << m_deferredOffers.size()
                           << "offer(s) without a relay; credentials were not ready";
                const QHash<QString, QByteArray> offers = m_deferredOffers;
                m_deferredOffers.clear();
                m_deferredOfferDeadlineMs = 0;
                for (auto it = offers.cbegin(); it != offers.cend(); ++it) {
                    acceptOffer(it.key(), it.value(), false);
                }
            } else {
                TurnCredentialClient::instance().prefetch();
            }
        }
    }

    if (!m_joining || m_joinFinished) {
        return;
    }

    if (m_serverAddress.isNull() && !m_resolving && m_firstPingMs > 0 &&
        now - m_firstPingMs >= kServerSilenceFailMs) {
        failJoin(QStringLiteral("Failed to resolve the NAT traversal server"));
        return;
    }

    if (serverLooksDead(now)) {
        failJoin(m_lastPongMs == 0 ? QStringLiteral("NAT traversal server did not answer")
                                   : QStringLiteral("Lost contact with the NAT traversal server"));
        return;
    }

    if (!m_hostLookupOk) {
        if (m_nextLookupMs == 0 || now >= m_nextLookupMs) {
            sendIndex(QByteArray(kNetplayRegistryProtocol) + "|LOOKUP|" + m_joinCode.toUtf8());
            m_nextLookupMs = now + kLookupIntervalMs;
        }
        if (m_lastPongMs > 0 && m_lookupDeadlineMs == 0) {
            m_lookupDeadlineMs = now + kLookupGiveUpMs;
        }
        if (m_lookupDeadlineMs > 0 && now >= m_lookupDeadlineMs) {
            failJoin(QStringLiteral("No host is using that code"));
        }
        return;
    }

    if (m_joiner == nullptr) {
        const bool relayReady = turnRelayReady();
        const bool brokerConfigured = TurnCredentialClient::instance().isConfigured();
        if (relayReady || !brokerConfigured || (m_turnWaitDeadlineMs > 0 && now >= m_turnWaitDeadlineMs)) {
            if (!relayReady) {
                qWarning() << "NAT traversal has no relay credentials; gathering direct candidates";
            }
            startRelayJoinIfReady();
        } else if (m_turnWaitDeadlineMs == 0) {
            TurnCredentialClient::instance().prefetch();
            m_turnWaitDeadlineMs = now + kTurnWaitMs;
            setJoinProgress(QStringLiteral("Waiting for relay credentials…"));
        }
        return;
    }

    if (m_offerGathered && !m_answerApplied && m_nextOfferMs == 0) {
        // Gathering already consumed the first deadline. The host still has to
        // finish its own relay gather before the answer exists.
        m_joinDeadlineMs = now + kRelayAnswerWaitMs;
        setJoinProgress(QStringLiteral("Waiting for the host to answer…"));
    }

    if (now >= m_joinDeadlineMs) {
        failJoin(m_answerApplied ? QStringLiteral("ICE connection timed out")
                 : m_offerGathered ? QStringLiteral("Timed out waiting for the host ICE answer")
                                   : QStringLiteral("Timed out gathering ICE candidates"));
        return;
    }

    if (m_offerGathered && !m_answerApplied && (m_nextOfferMs == 0 || now >= m_nextOfferMs)) {
        publishValue(offerKey(m_joinCode, m_joinerId), m_localOffer);
        m_nextOfferMs = now + (m_offerAcked ? kAckedAnswerRefreshMs : kOfferIntervalMs);
    }

    if (m_offerGathered && !m_joinReady && (m_nextAnswerPollMs == 0 || now >= m_nextAnswerPollMs)) {
        const QByteArray key = answerKey(m_joinCode, m_joinerId).toUtf8();
        sendIndex(QByteArray(kNetplayIndexProtocol) + "|GET|" + key);
        m_nextAnswerPollMs = now + kAnswerPollMs;
    }
}

void JuiceTraversal::onReadyRead()
{
    while (m_socket.hasPendingDatagrams()) {
        const QByteArray datagram = m_socket.receiveDatagram().data();
        if (datagram.startsWith(QByteArray(kNetplayRegistryProtocol))) {
            handleRegistryMessage(datagram);
        } else {
            handleIndexMessage(datagram);
        }
    }
}

bool JuiceTraversal::ensureServerAddress()
{
    if (!m_serverAddress.isNull()) {
        return true;
    }

    const QString hostname = netplayIndexServerHostname();
    QHostAddress address;
    if (address.setAddress(hostname)) {
        m_serverAddress = address;
        return true;
    }

    resolveServerAsync();
    return false;
}

void JuiceTraversal::resolveServerAsync()
{
    if (!m_serverAddress.isNull() || m_resolving) {
        return;
    }

    const QString hostname = netplayIndexServerHostname();
    QHostAddress address;
    if (address.setAddress(hostname)) {
        m_serverAddress = address;
        return;
    }

    m_resolving = true;
    const int lookupId = ++m_resolveId;
    qInfo() << "JuiceTraversal: resolving" << hostname;
    QHostInfo::lookupHost(hostname, this, [this, lookupId, hostname](const QHostInfo& info) {
        if (lookupId != m_resolveId) {
            return;
        }
        m_resolving = false;
        if (info.error() != QHostInfo::NoError) {
            qWarning() << "JuiceTraversal: failed to resolve" << hostname << info.errorString();
            if (m_joining) {
                failJoin(QStringLiteral("Failed to resolve the NAT traversal server"));
            }
            return;
        }
        for (const QHostAddress& resolved : info.addresses()) {
            if (resolved.protocol() == QAbstractSocket::IPv4Protocol) {
                m_serverAddress = resolved;
                qInfo() << "JuiceTraversal: index server is" << resolved.toString();
                onTick();
                return;
            }
        }
        qWarning() << "JuiceTraversal: no IPv4 address for" << hostname;
        if (m_joining) {
            failJoin(QStringLiteral("NAT traversal server has no IPv4 address"));
        }
    });
}

void JuiceTraversal::sendIndex(const QByteArray& message)
{
    if (message.isEmpty()) {
        return;
    }
    if (m_socket.state() != QAbstractSocket::BoundState) {
        if (!m_socket.bind(QHostAddress::AnyIPv4, 0, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
            qWarning() << "JuiceTraversal: index socket bind failed:" << m_socket.errorString();
            return;
        }
    }
    if (!ensureServerAddress()) {
        return;
    }
    if (m_socket.writeDatagram(message, m_serverAddress, static_cast<quint16>(kNetplayRegistryPort)) < 0) {
        qWarning() << "JuiceTraversal: index send failed:" << m_socket.errorString();
        return;
    }
    if (m_firstPingMs == 0 && !message.contains("|PING")) {
        m_firstPingMs = monotonicMs();
    }
}

void JuiceTraversal::sendPing()
{
    sendIndex(QByteArray(kNetplayIndexProtocol) + "|PING");
}

void JuiceTraversal::markServerAlive()
{
    m_lastPongMs = monotonicMs();
}

bool JuiceTraversal::serverLooksDead(qint64 nowMs) const
{
    if (m_firstPingMs == 0 || m_serverAddress.isNull()) {
        return false;
    }
    const qint64 lastHeard = m_lastPongMs > 0 ? m_lastPongMs : m_firstPingMs;
    return nowMs - lastHeard >= kServerSilenceFailMs;
}

void JuiceTraversal::setJoinProgress(const QString& status)
{
    if (status.isEmpty() || status == m_lastProgress) {
        return;
    }
    m_lastProgress = status;
    emit joinProgress(status);
}

bool JuiceTraversal::turnRelayReady() const
{
    return turnRelayAvailable();
}

void JuiceTraversal::startRelayJoinIfReady()
{
    if (!m_joining || m_joinFinished || !m_hostLookupOk || m_joiner != nullptr) {
        return;
    }
    const bool relayReady = turnRelayReady();
    if (!relayReady && TurnCredentialClient::instance().isConfigured()) {
        const qint64 now = monotonicMs();
        if (m_turnWaitDeadlineMs == 0 || now < m_turnWaitDeadlineMs) {
            return;
        }
    }
    m_turnWaitDeadlineMs = 0;
    m_joinDeadlineMs = monotonicMs() + kGatherTimeoutMs;
    startJoinerPeer(relayReady);
}

void JuiceTraversal::handleRegistryMessage(const QByteArray& datagram)
{
    const QList<QByteArray> parts = datagram.split('|');
    if (parts.size() < 2 || parts[0] != QByteArray(kNetplayRegistryProtocol)) {
        return;
    }

    markServerAlive();
    if (!m_joining || m_hostLookupOk || m_joinFinished) {
        return;
    }

    if (parts[1] == "LOOKUPOK" && parts.size() >= 3) {
        const QString code = normalizeTraversalCode(QString::fromUtf8(parts[2]));
        if (code != m_joinCode) {
            return;
        }
        m_hostLookupOk = true;
        m_lookupDeadlineMs = 0;
        qInfo() << "NAT traversal host code" << code << "is registered";
        startRelayJoinIfReady();
        return;
    }

    if (parts[1] == "LOOKUPFAIL") {
        const QByteArray reason = parts.size() >= 4 ? parts[3] : QByteArray();
        if (reason != "INVALID" && parts.size() >= 3) {
            const QString code = normalizeTraversalCode(QString::fromUtf8(parts[2]));
            if (!code.isEmpty() && code != m_joinCode) {
                return;
            }
        }
        failJoin(reason == "INVALID" ? QStringLiteral("Invalid host code")
                                      : QStringLiteral("No host is using that code"));
    }
}

void JuiceTraversal::handleIndexMessage(const QByteArray& datagram)
{
    if (!datagram.startsWith(QByteArray(kNetplayIndexProtocol))) {
        return;
    }

    const QList<QByteArray> parts = datagram.split('|');
    if (parts.size() < 2) {
        return;
    }

    markServerAlive();

    if (parts[1] == "PONG") {
        return;
    }

    if (parts[1] == "SETOK" && parts.size() >= 3) {
        const QString key = QString::fromUtf8(parts[2]);
        if (m_joining && key == offerKey(m_joinCode, m_joinerId)) {
            m_offerAcked = true;
        }
        if (m_hosting && key.endsWith(QStringLiteral(".ans"))) {
            const QString prefix = QStringLiteral("ice/%1/").arg(m_hostCode);
            if (key.startsWith(prefix)) {
                QString joinerId = key.mid(prefix.size());
                joinerId.chop(4);
                if (m_pendingAnswers.contains(joinerId)) {
                    m_pendingAnswers[joinerId].acked = true;
                }
            }
        }
        return;
    }

    if (parts[1] == "LISTOK" && m_hosting) {
        const QStringList keys = parts.size() >= 3 ? QString::fromUtf8(parts[2]).split(',', Qt::SkipEmptyParts)
                                                    : QStringList();
        const QString prefix = QStringLiteral("ice/%1/").arg(m_hostCode);
        for (const QString& key : keys) {
            if (!key.startsWith(prefix) || key.endsWith(QStringLiteral(".ans"))) {
                continue;
            }
            const QString joinerId = key.mid(prefix.size());
            if (!isJoinerId(joinerId)) {
                continue;
            }
            if (JuicePeer* existing = m_hostPeers.value(joinerId)) {
                if (existing->isLinked()) {
                    continue;
                }
            }
            sendIndex(QByteArray(kNetplayIndexProtocol) + "|GET|" + key.toUtf8());
        }
        return;
    }

    if (parts[1] == "GETOK" && parts.size() >= 4) {
        const QString key = QString::fromUtf8(parts[2]);
        QByteArray value = parts[3];
        if (value.startsWith("B64:")) {
            value = QByteArray::fromBase64(value.mid(4));
        }
        if (value.isEmpty()) {
            return;
        }

        if (m_joining && key == answerKey(m_joinCode, m_joinerId) && m_joiner != nullptr && !m_joinReady) {
            if (!m_answerApplied) {
                m_answerApplied = true;
                const qint64 iceDeadline = monotonicMs() + kIceConnectTimeoutMs;
                if (m_joinDeadlineMs < iceDeadline) {
                    m_joinDeadlineMs = iceDeadline;
                }
                qInfo() << "libjuice received host ICE answer";
                setJoinProgress(QStringLiteral("Opening the connection…"));
            }
            m_joiner->applyRemoteDescription(value);
            return;
        }

        if (m_hosting) {
            const QString prefix = QStringLiteral("ice/%1/").arg(m_hostCode);
            if (key.startsWith(prefix) && !key.endsWith(QStringLiteral(".ans"))) {
                const QString joinerId = key.mid(prefix.size());
                if (isJoinerId(joinerId)) {
                    acceptOffer(joinerId, value);
                }
            }
        }
    }
}

void JuiceTraversal::publishValue(const QString& key, const QByteArray& value)
{
    if (!isValidIndexKey(key) || value.isEmpty()) {
        return;
    }
    const QByteArray message = QByteArray(kNetplayIndexProtocol) + "|SET|" + key.toUtf8() + "|B64:" +
                               value.toBase64();
    sendIndex(message);
}

void JuiceTraversal::deleteKey(const QString& key)
{
    if (!isValidIndexKey(key)) {
        return;
    }
    sendIndex(QByteArray(kNetplayIndexProtocol) + "|DEL|" + key.toUtf8());
}

void JuiceTraversal::startJoinerPeer(bool useTurn)
{
    m_joiner = new JuicePeer(JuicePeer::Role::Joiner, 0, this);
    m_joiner->onLocalDescription = [this](const QByteArray& sdp) {
        if (!m_joining) {
            return;
        }
        m_localOffer = sdp;
        m_offerGathered = true;
        m_offerAcked = false;
        m_nextOfferMs = 0;
        qInfo() << "libjuice gathered local description for" << m_joinCode
                << (iceSdpHasRelay(sdp) ? "with TURN relay candidates" : "without TURN relay candidates");
        setJoinProgress(QStringLiteral("Waiting for the host to answer…"));
    };
    m_joiner->onConnected = [this](quint16 port) {
        if (!m_joining || m_joinFinished) {
            return;
        }
        m_joinReady = true;
        m_joinFinished = true;
        m_joinProxyPort = port;
        qInfo() << "libjuice NAT traversal connected, local proxy port" << port;
        emit joinSucceeded(port);
    };
    m_joiner->onFailed = [this](const QString& reason) {
        failJoin(reason);
    };

    setJoinProgress(QStringLiteral("Gathering connection candidates…"));
    if (!m_joiner->start(QByteArray(), useTurn)) {
        failJoin(QStringLiteral("Failed to start ICE gathering"));
    }
}

void JuiceTraversal::failJoin(const QString& reason)
{
    // A successful connect sets m_joinFinished while the agent is still live.
    // A later failure still has to be reported, or the UI keeps dialing the
    // localhost proxy after the tunnel is gone.
    if (!m_joining || (m_joinFinished && !m_joinReady)) {
        return;
    }
    m_joinFinished = true;
    m_joinReady = false;
    qWarning() << "JuiceTraversal:" << reason;

    const QString hostCode = m_joinCode;
    const QString joinerId = m_joinerId;
    m_joining = false;
    m_joinCode.clear();
    m_joinerId.clear();
    m_localOffer.clear();
    m_offerGathered = false;
    m_answerApplied = false;
    m_hostLookupOk = false;
    m_offerAcked = false;
    m_joinProxyPort = 0;
    m_turnWaitDeadlineMs = 0;
    m_nextLookupMs = 0;
    m_lookupDeadlineMs = 0;
    m_lastProgress.clear();
    if (m_joiner != nullptr) {
        m_joiner->detach();
        m_joiner->deleteLater();
        m_joiner = nullptr;
    }
    if (!m_hosting) {
        m_timer.stop();
    }
    if (!hostCode.isEmpty() && !joinerId.isEmpty()) {
        deleteKey(offerKey(hostCode, joinerId));
        deleteKey(answerKey(hostCode, joinerId));
    }

    // Defer the signal so ICE callbacks and agent teardown are off the stack
    // before the UI opens a dialog. A newer join or cancel bumps the token.
    const int token = ++m_failureToken;
    QTimer::singleShot(0, this, [this, reason, token]() {
        if (token != m_failureToken) {
            return;
        }
        emit joinFailed(reason);
    });
}

void JuiceTraversal::resetJoin()
{
    m_joining = false;
    m_joinReady = false;
    m_joinFinished = false;
    m_offerGathered = false;
    m_offerAcked = false;
    m_answerApplied = false;
    m_hostLookupOk = false;
    m_localOffer.clear();
    m_joinCode.clear();
    m_joinerId.clear();
    m_joinProxyPort = 0;
    m_turnWaitDeadlineMs = 0;
    m_nextLookupMs = 0;
    m_lookupDeadlineMs = 0;
    m_firstPingMs = 0;
    m_lastPongMs = 0;
    m_nextPingMs = 0;
    m_lastProgress.clear();
    if (m_joiner != nullptr) {
        m_joiner->detach();
        m_joiner->deleteLater();
        m_joiner = nullptr;
    }
}

void JuiceTraversal::acceptOffer(const QString& joinerId, const QByteArray& sdp, bool waitForTurn)
{
    if (!m_hosting || sdp.isEmpty()) {
        return;
    }
    if (JuicePeer* existing = m_hostPeers.value(joinerId)) {
        if (existing->isLinked()) {
            return;
        }
        const QByteArray ufrag = iceUfrag(sdp);
        const QByteArray current = existing->remoteUfrag();
        if (current.isEmpty() || ufrag.isEmpty() || current == ufrag) {
            m_deferredOffers.remove(joinerId);
            existing->applyRemoteDescription(sdp);
            return;
        }
        m_hostPeers.remove(joinerId);
        m_pendingAnswers.remove(joinerId);
        existing->detach();
        existing->deleteLater();
        qInfo() << "NAT traversal replacing ICE session for" << joinerId;
    }

    if (waitForTurn && !turnRelayReady()) {
        TurnCredentialClient::instance().prefetch();
        m_deferredOffers.insert(joinerId, sdp);
        if (m_deferredOfferDeadlineMs == 0) {
            m_deferredOfferDeadlineMs = monotonicMs() + kTurnWaitMs;
        }
        qInfo() << "NAT traversal holding offer from" << joinerId << "until relay credentials are ready";
        return;
    }
    m_deferredOffers.remove(joinerId);

    auto* peer = new JuicePeer(JuicePeer::Role::Host, m_signalingPort, this);
    peer->onLocalDescription = [this, joinerId](const QByteArray& answer) {
        if (!m_hosting) {
            return;
        }
        PendingAnswer pending;
        pending.sdp = answer;
        pending.acked = false;
        pending.nextPublishMs = 0;
        m_pendingAnswers.insert(joinerId, pending);
        qInfo() << "NAT traversal answering" << joinerId << "— publishing the ICE answer until the server acks";
        publishValue(answerKey(m_hostCode, joinerId), answer);
    };
    peer->onFailed = [this, joinerId](const QString& reason) {
        qWarning() << "libjuice joiner" << joinerId << "failed:" << reason;
        m_pendingAnswers.remove(joinerId);
        if (JuicePeer* existing = m_hostPeers.take(joinerId)) {
            existing->detach();
            existing->deleteLater();
        }
    };
    m_hostPeers.insert(joinerId, peer);
    const bool useTurn = turnRelayReady();
    qInfo() << "NAT traversal answering" << joinerId
            << (useTurn ? "with direct and relay candidates" : "with direct candidates");
    peer->start(sdp, useTurn);
}

QString JuiceTraversal::offerKey(const QString& hostCode, const QString& joinerId) const
{
    return QStringLiteral("ice/%1/%2").arg(hostCode, joinerId);
}

QString JuiceTraversal::answerKey(const QString& hostCode, const QString& joinerId) const
{
    return offerKey(hostCode, joinerId) + QStringLiteral(".ans");
}

} // namespace UserInterface::Netplay
