#include "link.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <random>

namespace tf {

namespace {

constexpr const char *kMulticastAddr = "224.76.78.75"; // L, N, K
constexpr uint8_t kHeader[8] = {'_', 'a', 's', 'd', 'p', '_', 'v', '1'};
constexpr uint8_t kMeasHeader[8] = {'_', 'l', 'm', 'p', '_', 'v', '1', 0};

constexpr uint32_t kKeyTimeline = 0x5F5F746Cu;  // "__tl"
constexpr uint32_t kKeySession = 0x73657373u;   // "sess"
constexpr uint32_t kKeyMeasEp4 = 0x6D657034u;   // "mep4"
constexpr uint32_t kKeyStartStop = 0x73747374u; // "stst"

constexpr uint8_t kMsgAlive = 1;
constexpr uint8_t kMsgResponse = 2;
constexpr uint8_t kMsgByeBye = 3;

constexpr uint8_t kMeasPing = 1;
constexpr uint8_t kMeasPong = 2;

void putU16(std::vector<uint8_t> &out, uint16_t v) {
    out.push_back(uint8_t((v >> 8) & 0xFF));
    out.push_back(uint8_t(v & 0xFF));
}

void putU32(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back(uint8_t((v >> 24) & 0xFF));
    out.push_back(uint8_t((v >> 16) & 0xFF));
    out.push_back(uint8_t((v >> 8) & 0xFF));
    out.push_back(uint8_t(v & 0xFF));
}

void putI64(std::vector<uint8_t> &out, int64_t v) {
    const uint64_t u = static_cast<uint64_t>(v);
    for (int shift = 56; shift >= 0; shift -= 8)
        out.push_back(uint8_t((u >> shift) & 0xFF));
}

uint16_t getU16(const uint8_t *p) { return uint16_t((uint16_t(p[0]) << 8) | uint16_t(p[1])); }

uint32_t getU32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

int64_t getI64(const uint8_t *p) {
    uint64_t u = 0;
    for (int i = 0; i < 8; ++i)
        u = (u << 8) | uint64_t(p[i]);
    return static_cast<int64_t>(u);
}

std::string idKey(const uint8_t id[8]) { return std::string(reinterpret_cast<const char *>(id), 8); }

int compareSessionId(const uint8_t a[8], const uint8_t b[8]) { return std::memcmp(a, b, 8); }

#ifdef _WIN32
void closeSocket(SOCKET fd) { closesocket(fd); }
bool nonblocking(SOCKET fd) {
    u_long on = 1;
    return ioctlsocket(fd, FIONBIO, &on) == 0;
}
#else
void closeSocket(int fd) { close(fd); }
bool nonblocking(int fd) { return fcntl(fd, F_SETFL, O_NONBLOCK) == 0; }
#endif

template <typename Value>
int setOption(auto fd, int level, int key, const Value &value) {
    return setsockopt(fd, level, key, reinterpret_cast<const char *>(&value), sizeof(value));
}

uint32_t detectLocalIpv4() {
    auto fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd == decltype(fd)(-1))
        return INADDR_LOOPBACK;
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(20808);
    inet_pton(AF_INET, "224.76.78.75", &remote.sin_addr);
    uint32_t ip = INADDR_LOOPBACK;
    if (connect(fd, reinterpret_cast<sockaddr *>(&remote), sizeof(remote)) == 0) {
        sockaddr_in local{};
        socklen_t len = sizeof(local);
        if (getsockname(fd, reinterpret_cast<sockaddr *>(&local), &len) == 0 && local.sin_addr.s_addr != 0)
            ip = ntohl(local.sin_addr.s_addr);
    }
    closeSocket(fd);
    return ip;
}

}

int64_t LinkEngine::nowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

double LinkEngine::Timeline::beatAt(int64_t nowUs) const {
    const double usPerBeat = 60.0e6 / std::clamp(bpm, 20.0, 999.0);
    return beatOrigin + double(nowUs - timeOriginUs) / usPerBeat;
}

double LinkEngine::Timeline::phaseAt(int64_t nowUs, double quantum) const {
    if (quantum <= 0.0)
        return 0.0;
    const double b = beatAt(nowUs);
    double p = std::fmod(b, quantum);
    if (p < 0.0)
        p += quantum;
    return p;
}

int64_t LinkEngine::Timeline::timeAtBeat(double beat) const {
    const double usPerBeat = 60.0e6 / std::clamp(bpm, 20.0, 999.0);
    return timeOriginUs + int64_t(std::llround((beat - beatOrigin) * usPerBeat));
}

LinkEngine::LinkEngine(uint16_t discoveryPort, double initialBpm) : m_port(discoveryPort) {
    std::random_device rd;
    std::mt19937_64 gen(rd());
    const uint64_t nid = gen();
    const uint64_t sid = gen();
    for (int i = 0; i < 8; ++i) {
        m_nodeId[i] = uint8_t((nid >> (8 * i)) & 0xFF);
        m_sessionId[i] = uint8_t((sid >> (8 * i)) & 0xFF);
    }
    m_timeline.bpm = std::clamp(initialBpm, 40.0, 240.0);
    m_timeline.beatOrigin = 0.0;
    m_timeline.timeOriginUs = nowUs();
    m_startStop.isPlaying = false;
    m_startStop.beat = 0.0;
    m_startStop.timeUs = m_timeline.timeOriginUs;
}

LinkEngine::~LinkEngine() { setEnabled(false); }

void LinkEngine::setEnabled(bool on) {
    const bool was = m_enabled.exchange(on, std::memory_order_acq_rel);
    if (was == on)
        return;
    if (on) {
        {
            std::lock_guard lock(m_lock);
            m_error.clear();
            m_peers.clear();
        }
        startSockets();
        m_running.store(true, std::memory_order_release);
        m_thread = std::thread([this] { run(); });
    } else {
        m_running.store(false, std::memory_order_release);
        if (m_thread.joinable())
            m_thread.join();
        stopSockets();
        std::lock_guard lock(m_lock);
        m_peers.clear();
    }
}

void LinkEngine::setTempo(double bpm) {
    bpm = std::clamp(bpm, 40.0, 240.0);
    const int64_t now = nowUs();
    bool send = false;
    {
        std::lock_guard lock(m_lock);
        if (std::fabs(m_timeline.bpm - bpm) < 1e-4)
            return;
        m_timeline.beatOrigin = m_timeline.beatAt(now);
        m_timeline.timeOriginUs = now;
        m_timeline.bpm = bpm;
        send = m_enabled.load(std::memory_order_relaxed);
    }
    if (send && m_mcastFd != invalidSocket)
        sendDiscovery(kMsgAlive);
}

void LinkEngine::setPlaying(bool playing) {
    const int64_t now = nowUs();
    bool send = false;
    {
        std::lock_guard lock(m_lock);
        if (m_startStop.isPlaying == playing)
            return;
        m_startStop.isPlaying = playing;
        m_startStop.beat = m_timeline.beatAt(now);
        m_startStop.timeUs = now;
        send = m_enabled.load(std::memory_order_relaxed) && m_startStopSync.load(std::memory_order_relaxed);
    }
    if (send && m_mcastFd != invalidSocket)
        sendDiscovery(kMsgAlive);
}

LinkEngine::State LinkEngine::state(int64_t atUs) const {
    const int64_t t = atUs > 0 ? atUs : nowUs();
    std::lock_guard lock(m_lock);
    State s;
    s.enabled = m_enabled.load(std::memory_order_relaxed);
    s.peers = int(m_peers.size());
    s.bpm = m_timeline.bpm;
    s.beat = m_timeline.beatAt(t);
    s.phase = m_timeline.phaseAt(t, 4.0);
    s.isPlaying = m_startStop.isPlaying;
    s.tempoSeq = m_tempoSeq;
    s.startStopSeq = m_startStopSeq;
    s.error = m_error;
    return s;
}

std::vector<uint8_t> LinkEngine::encodePacket(const Packet &pkt) {
    std::vector<uint8_t> out;
    out.reserve(128);
    out.insert(out.end(), std::begin(kHeader), std::end(kHeader));
    out.push_back(pkt.msgType);
    out.push_back(pkt.ttl);
    putU16(out, 0); // group id
    out.insert(out.end(), pkt.nodeId, pkt.nodeId + 8);

    // Session ID
    putU32(out, kKeySession);
    putU32(out, 8);
    out.insert(out.end(), pkt.sessionId, pkt.sessionId + 8);

    // Timeline
    if (pkt.hasTimeline) {
        putU32(out, kKeyTimeline);
        putU32(out, 24);
        const int64_t usPerBeat = int64_t(std::llround(60.0e6 / std::clamp(pkt.timeline.bpm, 20.0, 999.0)));
        const int64_t microBeats = int64_t(std::llround(pkt.timeline.beatOrigin * 1.0e6));
        putI64(out, usPerBeat);
        putI64(out, microBeats);
        putI64(out, pkt.timeline.timeOriginUs);
    }

    // Start/Stop state
    if (pkt.hasStartStop) {
        putU32(out, kKeyStartStop);
        putU32(out, 17);
        out.push_back(pkt.startStop.isPlaying ? 1 : 0);
        putI64(out, int64_t(std::llround(pkt.startStop.beat * 1.0e6)));
        putI64(out, pkt.startStop.timeUs);
    }

    // Measurement endpoint
    if (pkt.hasMeasurement && pkt.measPort > 0) {
        putU32(out, kKeyMeasEp4);
        putU32(out, 6);
        putU32(out, pkt.measIp);
        putU16(out, pkt.measPort);
    }

    return out;
}

bool LinkEngine::decodePacket(const uint8_t *data, size_t len, Packet &out) {
    if (len < 20 || std::memcmp(data, kHeader, 8) != 0)
        return false;
    out = Packet{};
    out.msgType = data[8];
    out.ttl = data[9];
    std::memcpy(out.nodeId, data + 12, 8);

    size_t pos = 20;
    while (pos + 8 <= len) {
        const uint32_t key = getU32(data + pos);
        const uint32_t sz = getU32(data + pos + 4);
        pos += 8;
        if (pos + sz > len)
            break;
        if (key == kKeySession && sz == 8) {
            std::memcpy(out.sessionId, data + pos, 8);
        } else if (key == kKeyTimeline && sz == 24) {
            const int64_t usPerBeat = getI64(data + pos);
            const int64_t microBeats = getI64(data + pos + 8);
            const int64_t timeUs = getI64(data + pos + 16);
            if (usPerBeat >= 60000 && usPerBeat <= 3000000) {
                out.hasTimeline = true;
                out.timeline.bpm = 60.0e6 / double(usPerBeat);
                out.timeline.beatOrigin = double(microBeats) * 1.0e-6;
                out.timeline.timeOriginUs = timeUs;
            }
        } else if (key == kKeyStartStop && sz == 17) {
            out.hasStartStop = true;
            out.startStop.isPlaying = data[pos] != 0;
            out.startStop.beat = double(getI64(data + pos + 1)) * 1.0e-6;
            out.startStop.timeUs = getI64(data + pos + 9);
        } else if (key == kKeyMeasEp4 && sz == 6) {
            out.hasMeasurement = true;
            out.measIp = getU32(data + pos);
            out.measPort = getU16(data + pos + 4);
        }
        pos += sz;
    }
    return out.msgType >= kMsgAlive && out.msgType <= kMsgByeBye;
}

void LinkEngine::startSockets() {
#ifdef _WIN32
    WSADATA data{};
    m_winsockStarted = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    if (!m_winsockStarted) {
        std::lock_guard lock(m_lock);
        m_error = "Cannot initialize Winsock for Link.";
        return;
    }
#endif
    m_localIp = detectLocalIpv4();

    // Unicast measurement socket on ephemeral port.
    m_measFd = socket(AF_INET, SOCK_DGRAM, 0);
    if (m_measFd != invalidSocket && !nonblocking(m_measFd)) {
        closeSocket(m_measFd);
        m_measFd = invalidSocket;
    }
    if (m_measFd != invalidSocket) {
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        addr.sin_port = 0;
        if (bind(m_measFd, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == 0) {
            socklen_t len = sizeof(addr);
            if (getsockname(m_measFd, reinterpret_cast<sockaddr *>(&addr), &len) == 0)
                m_localMeasPort = ntohs(addr.sin_port);
        }
    }

    // Multicast discovery socket.
    m_mcastFd = socket(AF_INET, SOCK_DGRAM, 0);
    if (m_mcastFd == invalidSocket) {
        std::lock_guard lock(m_lock);
        m_error = "Cannot open Link UDP socket.";
        return;
    }
    if (!nonblocking(m_mcastFd)) {
        closeSocket(m_mcastFd);
        m_mcastFd = invalidSocket;
        std::lock_guard lock(m_lock);
        m_error = "Cannot configure Link UDP socket.";
        return;
    }
    int yes = 1;
    setOption(m_mcastFd, SOL_SOCKET, SO_REUSEADDR, yes);
#ifdef SO_REUSEPORT
    setOption(m_mcastFd, SOL_SOCKET, SO_REUSEPORT, yes);
#endif
#ifdef _WIN32
    DWORD loop = 1, ttl = 2;
#else
    uint8_t loop = 1, ttl = 2;
#endif
    setOption(m_mcastFd, IPPROTO_IP, IP_MULTICAST_LOOP, loop);
    setOption(m_mcastFd, IPPROTO_IP, IP_MULTICAST_TTL, ttl);

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    bindAddr.sin_port = htons(m_port);
    if (bind(m_mcastFd, reinterpret_cast<sockaddr *>(&bindAddr), sizeof(bindAddr)) != 0) {
        std::lock_guard lock(m_lock);
        m_error = "Cannot bind Link port.";
        closeSocket(m_mcastFd);
        m_mcastFd = invalidSocket;
        return;
    }

    ip_mreq mreq{};
    inet_pton(AF_INET, kMulticastAddr, &mreq.imr_multiaddr);
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    if (setOption(m_mcastFd, IPPROTO_IP, IP_ADD_MEMBERSHIP, mreq) != 0) {
        // Fallback to loopback interface if no LAN route exists.
        mreq.imr_interface.s_addr = htonl(INADDR_LOOPBACK);
        setOption(m_mcastFd, IPPROTO_IP, IP_ADD_MEMBERSHIP, mreq);
        in_addr lo{};
        lo.s_addr = htonl(INADDR_LOOPBACK);
        setOption(m_mcastFd, IPPROTO_IP, IP_MULTICAST_IF, lo);
    }
}

void LinkEngine::stopSockets() {
    if (m_mcastFd != invalidSocket) {
        sendDiscovery(kMsgByeBye);
        closeSocket(m_mcastFd);
        m_mcastFd = invalidSocket;
    }
    if (m_measFd != invalidSocket) {
        closeSocket(m_measFd);
        m_measFd = invalidSocket;
    }
    m_localMeasPort = 0;
#ifdef _WIN32
    if (m_winsockStarted) {
        WSACleanup();
        m_winsockStarted = false;
    }
#endif
}

void LinkEngine::sendDiscovery(uint8_t msgType, uint32_t destIp, uint16_t destPort) {
    if (m_mcastFd == invalidSocket)
        return;
    Packet pkt;
    pkt.msgType = msgType;
    pkt.ttl = 5;
    {
        std::lock_guard lock(m_lock);
        std::memcpy(pkt.nodeId, m_nodeId, 8);
        std::memcpy(pkt.sessionId, m_sessionId, 8);
        pkt.hasTimeline = true;
        pkt.timeline = m_timeline;
        pkt.hasStartStop = true;
        pkt.startStop = m_startStop;
        pkt.hasMeasurement = m_localMeasPort > 0;
        pkt.measIp = m_localIp;
        pkt.measPort = m_localMeasPort;
    }
    const std::vector<uint8_t> bytes = encodePacket(pkt);
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    if (destIp != 0 && destPort != 0) {
        dst.sin_addr.s_addr = htonl(destIp);
        dst.sin_port = htons(destPort);
    } else {
        inet_pton(AF_INET, kMulticastAddr, &dst.sin_addr);
        dst.sin_port = htons(m_port);
    }
    sendto(m_mcastFd, reinterpret_cast<const char *>(bytes.data()), int(bytes.size()), 0, reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
}

void LinkEngine::sendPing(Peer &peer, int64_t now) {
    if (m_measFd == invalidSocket || peer.measPort == 0)
        return;
    std::vector<uint8_t> buf;
    buf.reserve(32);
    buf.insert(buf.end(), std::begin(kMeasHeader), std::end(kMeasHeader));
    buf.push_back(kMeasPing);
    buf.insert(buf.end(), m_nodeId, m_nodeId + 8);
    putI64(buf, now);
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(peer.measIp ? peer.measIp : INADDR_LOOPBACK);
    dst.sin_port = htons(peer.measPort);
    sendto(m_measFd, reinterpret_cast<const char *>(buf.data()), int(buf.size()), 0, reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
    peer.lastPingUs = now;
}

void LinkEngine::handleDiscovery(const uint8_t *buf, size_t len, uint32_t srcIp, uint16_t srcPort, int64_t now) {
    Packet pkt;
    if (!decodePacket(buf, len, pkt))
        return;
    if (std::memcmp(pkt.nodeId, m_nodeId, 8) == 0)
        return; // our own multicast echo

    const std::string key = idKey(pkt.nodeId);
    bool shouldRespond = false;
    bool needPing = false;
    Peer pingTarget;

    {
        std::lock_guard lock(m_lock);
        if (pkt.msgType == kMsgByeBye) {
            m_peers.erase(key);
            return;
        }
        auto it = m_peers.find(key);
        const bool isNew = it == m_peers.end();
        Peer &peer = m_peers[key];
        if (isNew) {
            std::memcpy(peer.nodeId, pkt.nodeId, 8);
            shouldRespond = (pkt.msgType == kMsgAlive);
        }
        std::memcpy(peer.sessionId, pkt.sessionId, 8);
        peer.lastSeenUs = now;
        peer.ttlUs = std::max<int64_t>(2, pkt.ttl) * 1000000LL;
        if (pkt.hasMeasurement && pkt.measPort > 0) {
            peer.measIp = pkt.measIp ? pkt.measIp : srcIp;
            peer.measPort = pkt.measPort;
            if (!peer.offsetValid || now - peer.lastPingUs > 1000000LL) {
                needPing = true;
                pingTarget = peer;
                peer.lastPingUs = now;
            }
        }

        // Adopt peer's session & timeline when joining a session or when peer
        // updates tempo/timeline. Higher session ID wins initial tie-break so
        // two fresh peers converge deterministically to one timeline.
        const int cmp = compareSessionId(pkt.sessionId, m_sessionId);
        const bool sameSession = (cmp == 0);
        const bool adoptSession = !sameSession && (m_peers.size() == 1 ? cmp > 0 : cmp > 0);
        if (adoptSession)
            std::memcpy(m_sessionId, pkt.sessionId, 8);

        if (pkt.hasTimeline && (sameSession || adoptSession)) {
            const int64_t offset = peer.offsetValid ? peer.clockOffsetUs : 0;
            Timeline remote = pkt.timeline;
            remote.timeOriginUs -= offset; // convert peer clock -> local clock
            const double remoteBpm = std::clamp(remote.bpm, 40.0, 240.0);
            const bool bpmChanged = std::fabs(remoteBpm - m_timeline.bpm) > 0.01;
            const bool newer = remote.timeOriginUs > m_timeline.timeOriginUs + 2000;
            if (adoptSession || (newer && (bpmChanged || std::fabs(remote.phaseAt(now) - m_timeline.phaseAt(now)) > 0.02))) {
                m_timeline.bpm = remoteBpm;
                m_timeline.beatOrigin = remote.beatAt(now);
                m_timeline.timeOriginUs = now;
                ++m_tempoSeq;
            }
        }

        if (pkt.hasStartStop && m_startStopSync.load(std::memory_order_relaxed) && (sameSession || adoptSession)) {
            const int64_t offset = peer.offsetValid ? peer.clockOffsetUs : 0;
            const int64_t remoteTime = pkt.startStop.timeUs - offset;
            if (remoteTime > m_startStop.timeUs + 2000 && pkt.startStop.isPlaying != m_startStop.isPlaying) {
                m_startStop.isPlaying = pkt.startStop.isPlaying;
                m_startStop.beat = pkt.startStop.beat;
                m_startStop.timeUs = remoteTime;
                ++m_startStopSeq;
            }
        }
    }

    if (shouldRespond)
        sendDiscovery(kMsgResponse, srcIp, srcPort);
    if (needPing)
        sendPing(pingTarget, now);
}

void LinkEngine::handleMeasurement(const uint8_t *buf, size_t len, uint32_t srcIp, uint16_t srcPort, int64_t now) {
    if (len < 25 || std::memcmp(buf, kMeasHeader, 8) != 0)
        return;
    const uint8_t kind = buf[8];
    if (kind == kMeasPing && len >= 25) {
        const int64_t pingOriginUs = getI64(buf + 17);
        std::vector<uint8_t> pong;
        pong.reserve(33);
        pong.insert(pong.end(), std::begin(kMeasHeader), std::end(kMeasHeader));
        pong.push_back(kMeasPong);
        pong.insert(pong.end(), m_nodeId, m_nodeId + 8);
        putI64(pong, pingOriginUs);
        putI64(pong, now);
        sockaddr_in dst{};
        dst.sin_family = AF_INET;
        dst.sin_addr.s_addr = htonl(srcIp);
        dst.sin_port = htons(srcPort);
        sendto(m_measFd, reinterpret_cast<const char *>(pong.data()), int(pong.size()), 0, reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
    } else if (kind == kMeasPong && len >= 33) {
        const std::string key = idKey(buf + 9);
        const int64_t t0 = getI64(buf + 17);
        const int64_t peerTime = getI64(buf + 25);
        const int64_t rtt = now - t0;
        if (rtt < 0 || rtt > 500000)
            return;
        const int64_t midLocal = t0 + rtt / 2;
        const int64_t offset = peerTime - midLocal;
        std::lock_guard lock(m_lock);
        auto it = m_peers.find(key);
        if (it != m_peers.end()) {
            Peer &p = it->second;
            if (!p.offsetValid || rtt <= p.bestRttUs + 2000) {
                p.bestRttUs = std::min(p.bestRttUs, rtt);
                p.clockOffsetUs = p.offsetValid ? (p.clockOffsetUs * 3 + offset) / 4 : offset;
                p.offsetValid = true;
            }
        }
    }
}

void LinkEngine::prunePeers(int64_t now) {
    std::lock_guard lock(m_lock);
    for (auto it = m_peers.begin(); it != m_peers.end();) {
        if (now - it->second.lastSeenUs > it->second.ttlUs + 1500000LL)
            it = m_peers.erase(it);
        else
            ++it;
    }
}

void LinkEngine::run() {
    int64_t lastBroadcast = 0;
    uint8_t buf[2048];
    while (m_running.load(std::memory_order_acquire)) {
        const int64_t now = nowUs();
        if (now - lastBroadcast >= 1000000LL) { // 1 Hz Alive heartbeat
            sendDiscovery(kMsgAlive);
            prunePeers(now);
            lastBroadcast = now;
        }
        pollfd fds[2];
        int nfds = 0;
        if (m_mcastFd != invalidSocket)
            fds[nfds++] = {m_mcastFd, POLLIN, 0};
        if (m_measFd != invalidSocket)
            fds[nfds++] = {m_measFd, POLLIN, 0};
        if (nfds == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
#ifdef _WIN32
        const int ready = WSAPoll(fds, nfds, 50);
#else
        const int ready = poll(fds, nfds, 50);
#endif
        if (ready <= 0)
            continue;
        const int64_t recvNow = nowUs();
        for (int i = 0; i < nfds; ++i) {
            if (!(fds[i].revents & POLLIN))
                continue;
            for (;;) {
                sockaddr_in src{};
                socklen_t slen = sizeof(src);
                const auto n =
                    recvfrom(fds[i].fd, reinterpret_cast<char *>(buf), sizeof(buf), 0, reinterpret_cast<sockaddr *>(&src), &slen);
                if (n <= 0)
                    break;
                const uint32_t ip = ntohl(src.sin_addr.s_addr);
                const uint16_t port = ntohs(src.sin_port);
                if (fds[i].fd == m_mcastFd)
                    handleDiscovery(buf, size_t(n), ip, port, recvNow);
                else
                    handleMeasurement(buf, size_t(n), ip, port, recvNow);
            }
        }
    }
}

}
