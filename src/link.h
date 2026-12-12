#pragma once

// Ableton Link peer-to-peer beat, tempo and phase synchronization over UDP
// multicast (224.76.78.75:20808, Ableton Link v1 discovery & timeline protocol
// with unicast ping/pong clock-offset estimation).
//
// Zero external dependencies (system UDP sockets).
// Can be instantiated with custom port/loopback settings for unit tests.

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tf {

class LinkEngine {
public:
    struct State {
        bool enabled = false;
        int peers = 0;
        double bpm = 124.0;
        double beat = 0.0;
        double phase = 0.0; // 0..quantum (default 4 beats = 1 bar)
        bool isPlaying = false;
        uint64_t tempoSeq = 0;     // increments when a remote peer changes tempo
        uint64_t startStopSeq = 0; // increments when a remote peer toggles play/stop
        std::string error;
    };

    // Wire-level timeline & start/stop structs (exposed for serialization tests).
    struct Timeline {
        double bpm = 124.0;
        double beatOrigin = 0.0;
        int64_t timeOriginUs = 0; // local monotonic microseconds

        double beatAt(int64_t nowUs) const;
        double phaseAt(int64_t nowUs, double quantum = 4.0) const;
        int64_t timeAtBeat(double beat) const;
    };

    struct StartStop {
        bool isPlaying = false;
        double beat = 0.0;
        int64_t timeUs = 0;
    };

    struct Packet {
        uint8_t msgType = 1; // 1 = Alive, 2 = Response, 3 = ByeBye
        uint8_t ttl = 5;
        uint8_t nodeId[8] = {};
        uint8_t sessionId[8] = {};
        bool hasTimeline = false;
        Timeline timeline;
        bool hasStartStop = false;
        StartStop startStop;
        bool hasMeasurement = false;
        uint32_t measIp = 0; // host byte order
        uint16_t measPort = 0;
    };

    // port = 20808 (standard Ableton Link port); tests may override port.
    explicit LinkEngine(uint16_t discoveryPort = 20808, double initialBpm = 124.0);
    ~LinkEngine();

    void setEnabled(bool on);
    bool enabled() const { return m_enabled.load(std::memory_order_acquire); }

    void setStartStopSync(bool on) { m_startStopSync.store(on, std::memory_order_relaxed); }
    bool startStopSync() const { return m_startStopSync.load(std::memory_order_relaxed); }

    // Local player changed tempo or transport state: broadcast to peers.
    void setTempo(double bpm);
    void setPlaying(bool playing);

    // Current synchronized state at monotonic clock `nowUs` (or current time if 0).
    State state(int64_t nowUs = 0) const;

    static int64_t nowUs();

    // Wire codec (Ableton Link _asdp_v1_ discovery/timeline format).
    static std::vector<uint8_t> encodePacket(const Packet &pkt);
    static bool decodePacket(const uint8_t *data, size_t len, Packet &out);

private:
    struct Peer {
        uint8_t nodeId[8] = {};
        uint8_t sessionId[8] = {};
        int64_t lastSeenUs = 0;
        int64_t ttlUs = 5000000;
        uint32_t measIp = 0;
        uint16_t measPort = 0;
        // Estimated offset: peerTimeUs - localTimeUs (filtered by lowest RTT).
        int64_t clockOffsetUs = 0;
        int64_t bestRttUs = INT64_MAX;
        bool offsetValid = false;
        int64_t lastPingUs = 0;
    };

    void startSockets();
    void stopSockets();
    void run();
    void sendDiscovery(uint8_t msgType, uint32_t destIp = 0, uint16_t destPort = 0);
    void sendPing(Peer &peer, int64_t now);
    void handleDiscovery(const uint8_t *buf, size_t len, uint32_t srcIp, uint16_t srcPort, int64_t now);
    void handleMeasurement(const uint8_t *buf, size_t len, uint32_t srcIp, uint16_t srcPort, int64_t now);
    void prunePeers(int64_t now);

    uint16_t m_port = 20808;
    std::atomic<bool> m_enabled{false};
    std::atomic<bool> m_startStopSync{false};
    std::atomic<bool> m_running{false};
    std::thread m_thread;

#ifdef _WIN32
    using Socket = uintptr_t;
    bool m_winsockStarted = false;
#else
    using Socket = int;
#endif
    static constexpr Socket invalidSocket = Socket(-1);
    Socket m_mcastFd = invalidSocket;
    Socket m_measFd = invalidSocket;
    uint16_t m_localMeasPort = 0;
    uint32_t m_localIp = 0;

    mutable std::mutex m_lock;
    uint8_t m_nodeId[8] = {};
    uint8_t m_sessionId[8] = {};
    Timeline m_timeline;
    StartStop m_startStop;
    uint64_t m_tempoSeq = 0;
    uint64_t m_startStopSeq = 0;
    std::map<std::string, Peer> m_peers;
    std::string m_error;
};

}
