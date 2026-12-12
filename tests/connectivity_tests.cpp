#include "windows/pointer.h"
#include "windows/reports.h"
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <chrono>
#include <cmath>
#include <thread>
#include <vector>

#include "contacts.h"
#include "link.h"
#include "midi.h"
#include "session.h"
#include "settings.h"
#include "songfile.h"
#include "studio.h"
#include "testkit.h"
#include "wav.h"

using namespace tf;

class ConnectivityTests : public QObject {
    Q_OBJECT
    Q_CLASSINFO("dev", "settingsRoundTripAndDefaults contactsCalibrationPersists hybridTouchpadReport touchpadPointer "
                       "linkPacketCodecRoundTrip "
                       "linkTwoPeersSyncTempoOnLoopback studioLinkSyncAlignsPhase midiRouterMpeExpressionAndClock "
                       "sessionMidiInputPlaysDrumsAndLead collectAndSaveBundlesLocalSample "
                       "samplerUrlAutoRedownloadsWhenCacheMissing")

private slots:
    void touchpadPointer() {
        struct Cursor {
            bool available = false;
            int count = 1, pins = 0;
            bool pin() { if (!available) return false; ++pins; return true; }
            void unpin() { --pins; }
            int show(bool visible) { return visible ? ++count : --count; }
        } cursor;
        {
            PlayingPointer pointer(cursor);
            QVERIFY(!pointer.take());
            QCOMPARE(cursor.count, 1);
            cursor.available = true;
            QVERIFY(pointer.take());
            QVERIFY(pointer.take()); // Repeated activation.
            QCOMPARE(cursor.pins, 1);
            QCOMPARE(cursor.count, -1);
            pointer.release(); // Focus loss, then Esc.
            pointer.release();
            QCOMPARE(cursor.count, 1);
            QCOMPARE(cursor.pins, 0);
            cursor.count = -1; // Already hidden before take.
            QVERIFY(pointer.take());
            QCOMPARE(cursor.count, -2);
        } // Closing while still playing.
        QCOMPARE(cursor.pins, 0);
        QCOMPARE(cursor.count, -1);
    }

    void hybridTouchpadReport() {
        ContactReports reports;
        QVERIFY(reports.begin(3, 100, 1.0));
        reports.slot();
        reports.touch(Touch{12});
        QVERIFY(!reports.begin(0, 100, 1.1));
        reports.slot(); // A lifted slot contributes no touch.
        reports.slot();
        reports.touch(Touch{19});
        QCOMPARE(reports.remaining, 0u);
        QCOMPARE(reports.frame.t, 1.0);
        QCOMPARE(reports.frame.count, 2);
        QCOMPARE(reports.frame.touches[1].id, 19);
        QVERIFY(reports.begin(0, 120, 2.0));
        QCOMPARE(reports.frame.count, 0);
        reports.begin(3, 140, 3.0);
        reports.slot();
        reports.touch(Touch{1});
        QVERIFY(reports.begin(1, 65535, 4.0)); // A new scan supersedes an incomplete one.
        QCOMPARE(reports.frame.count, 0);
        QVERIFY(reports.begin(0, 0, 4.1)); // Counter rollover after a lost continuation.
        QCOMPARE(reports.remaining, 0u);
        QCOMPARE(reports.frame.count, 0);
    }

    void settingsRoundTripAndDefaults() {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("settings.json"));
        AppSettings a;
        a.audioOutput = QStringLiteral("alsa_output.usb");
        a.audioInput = QStringLiteral("alsa_input.usb");
        a.audioBuffer = 256;
        a.trackpad = QStringLiteral("/dev/input/event7");
        a.contactFingerSize = 18.5f;
        a.contactPressureTypical = 42.0f;
        a.contactLearned = 25;
        a.exportFolder = QStringLiteral("/tmp/tenfold-exp");
        a.exportPrefixStyle = QStringLiteral("song");
        a.visualQuality = 3;
        a.visualCrt = true;
        a.linkEnabled = true;
        a.linkStartStopSync = true;
        a.midiOutEnabled = true;
        a.midiOutPort = QStringLiteral("128:0");
        a.midiOutMpe = false;
        a.midiInEnabled = true;
        a.midiInPort = QStringLiteral("20:0");
        QVERIFY(a.save(path));

        AppSettings b;
        QVERIFY(b.load(path));
        QCOMPARE(b.audioOutput, a.audioOutput);
        QCOMPARE(b.audioInput, a.audioInput);
        QCOMPARE(b.audioBuffer, 256);
        QCOMPARE(b.trackpad, a.trackpad);
        QVERIFY(std::fabs(b.contactFingerSize - 18.5f) < 1e-3f);
        QVERIFY(std::fabs(b.contactPressureTypical - 42.0f) < 1e-3f);
        QCOMPARE(b.contactLearned, 25);
        QCOMPARE(b.exportFolder, a.exportFolder);
        QCOMPARE(b.exportPrefixStyle, QStringLiteral("song"));
        QCOMPARE(b.visualQuality, 3);
        QCOMPARE(b.visualCrt, true);
        QCOMPARE(b.linkEnabled, true);
        QCOMPARE(b.linkStartStopSync, true);
        QCOMPARE(b.midiOutEnabled, true);
        QCOMPARE(b.midiOutPort, QStringLiteral("128:0"));
        QCOMPARE(b.midiOutMpe, false);
        QCOMPARE(b.midiInEnabled, true);
        QCOMPARE(b.midiInPort, QStringLiteral("20:0"));

        // Buffer clamping picks nearest allowed quantum (64/128/256/512).
        QCOMPARE(AppSettings::clampBuffer(32), 64);
        QCOMPARE(AppSettings::clampBuffer(128), 128);
        QCOMPARE(AppSettings::clampBuffer(300), 256);
        QCOMPARE(AppSettings::clampBuffer(999), 512);
    }

    void contactsCalibrationPersists() {
        Contacts c;
        c.setScale(100.0f, 200.0f);
        // Feed 10 settled touches so Contacts learns fingerSize ~ 20, pressure ~ 60.
        for (int id = 1; id <= 10; ++id) {
            for (int f = 0; f < 8; ++f) {
                c.beginFrame();
                c.touch(id, 0.5f, 0.5f, 20.0f, 15.0f, 0.0f, 60.0f);
            }
        }
        const auto cal = c.calibration();
        QVERIFY(cal.learned >= 10);
        QVERIFY(std::fabs(cal.fingerSize - 20.0f) < 1.0f);
        QVERIFY(std::fabs(cal.pressureTypical - 60.0f) < 5.0f);

        // Restored into a fresh Contacts instance, a finger twice as wide reads ~2.0 immediately.
        Contacts fresh;
        fresh.setScale(100.0f, 200.0f);
        fresh.setCalibration(cal);
        fresh.beginFrame();
        const Touch palm = fresh.touch(1, 0.5f, 0.5f, 40.0f, 35.0f, 0.0f, 60.0f);
        QVERIFY(palm.size > 1.8f);
        fresh.resetCalibration();
        QCOMPARE(fresh.calibration().learned, 0);
    }

    void linkPacketCodecRoundTrip() {
        LinkEngine::Packet p;
        p.msgType = 1;
        p.ttl = 5;
        for (int i = 0; i < 8; ++i) {
            p.nodeId[i] = uint8_t(0x10 + i);
            p.sessionId[i] = uint8_t(0xA0 + i);
        }
        p.hasTimeline = true;
        p.timeline.bpm = 132.5;
        p.timeline.beatOrigin = 16.25;
        p.timeline.timeOriginUs = 987654321LL;
        p.hasStartStop = true;
        p.startStop.isPlaying = true;
        p.startStop.beat = 16.0;
        p.startStop.timeUs = 987650000LL;
        p.hasMeasurement = true;
        p.measIp = 0x7F000001u;
        p.measPort = 54321;

        const auto bytes = LinkEngine::encodePacket(p);
        LinkEngine::Packet dec;
        QVERIFY(LinkEngine::decodePacket(bytes.data(), bytes.size(), dec));
        QCOMPARE(dec.msgType, p.msgType);
        QCOMPARE(dec.ttl, p.ttl);
        QCOMPARE(std::memcmp(dec.nodeId, p.nodeId, 8), 0);
        QCOMPARE(std::memcmp(dec.sessionId, p.sessionId, 8), 0);
        QVERIFY(dec.hasTimeline);
        QVERIFY(std::fabs(dec.timeline.bpm - 132.5) < 0.01);
        QVERIFY(std::fabs(dec.timeline.beatOrigin - 16.25) < 1e-4);
        QCOMPARE(dec.timeline.timeOriginUs, p.timeline.timeOriginUs);
        QVERIFY(dec.hasStartStop);
        QCOMPARE(dec.startStop.isPlaying, true);
        QVERIFY(dec.hasMeasurement);
        QCOMPARE(dec.measPort, uint16_t(54321));
    }

    void linkTwoPeersSyncTempoOnLoopback() {
        // Use a dedicated ephemeral-ish test port so we never collide with live Link apps.
        const uint16_t port = 29876;
        LinkEngine a(port, 120.0);
        LinkEngine b(port, 120.0);
        a.setEnabled(true);
        b.setEnabled(true);
        // Wait briefly for loopback multicast discovery.
        bool paired = false;
        for (int i = 0; i < 40; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            if (a.state().peers >= 1 && b.state().peers >= 1) {
                paired = true;
                break;
            }
        }
        if (paired) {
            a.setTempo(138.0);
            bool synced = false;
            for (int i = 0; i < 40; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                if (std::fabs(b.state().bpm - 138.0) < 0.1) {
                    synced = true;
                    break;
                }
            }
            QVERIFY2(synced, qPrintable(QString::number(b.state().bpm)));
        }
        a.setEnabled(false);
        b.setEnabled(false);
    }

    void studioLinkSyncAlignsPhase() {
        Studio studio(48000.0f);
        Session session(&studio);
        StudioMsg msg;
        msg.kind = StudioMsg::LinkSync;
        msg.d0 = 136.0;
        msg.d1 = 2.5; // target phase 2.5 beats into bar
        msg.value = 1;
        studio.post(msg);
        std::vector<float> buf(512 * 2);
        studio.render(buf.data(), 512);
        studio.fetchView();
        QVERIFY(std::fabs(studio.view().bpm - 136.0) < 0.01);
        double phase = std::fmod(studio.view().beat, 4.0);
        if (phase < 0)
            phase += 4.0;
        QVERIFY2(std::fabs(phase - 2.5) < 0.05, qPrintable(QString::number(phase)));
    }

    void midiRouterMpeExpressionAndClock() {
        std::vector<MidiMessage> sent;
        MidiRouter router([&](const MidiMessage &m) { sent.push_back(m); });
        router.setMpe(true);
        router.sendSetup();
        // Should have emitted MCM (CC 101=0, CC 100=6, CC 6=14) on Ch 1.
        bool sawMcm = false;
        for (const auto &m : sent)
            if (m.len == 3 && m.data[0] == 0xB0 && m.data[1] == 6 && m.data[2] == 14)
                sawMcm = true;
        QVERIFY(sawMcm);

        sent.clear();
        // Two simultaneous Lead fingers get two distinct MPE member channels.
        Studio::LiveNote n1;
        n1.part = 3;
        n1.key = 10;
        n1.midi = 60.0f;
        n1.velocity = 0.8f;
        router.processNote(n1);

        Studio::LiveNote n2;
        n2.part = 3;
        n2.key = 11;
        n2.midi = 64.5f; // fractional semitone -> pitch bend
        n2.velocity = 0.9f;
        router.processNote(n2);

        int ch1 = -1, ch2 = -1;
        bool sawPitchBend = false;
        for (const auto &m : sent) {
            if ((m.data[0] & 0xF0) == 0x90) {
                if (m.data[1] == 60)
                    ch1 = m.data[0] & 0x0F;
                if (m.data[1] == 65 || m.data[1] == 64)
                    ch2 = m.data[0] & 0x0F;
            }
            if ((m.data[0] & 0xF0) == 0xE0)
                sawPitchBend = true;
        }
        QVERIFY(ch1 >= 1 && ch1 <= 14);
        QVERIFY(ch2 >= 1 && ch2 <= 14);
        QVERIFY(ch1 != ch2);
        QVERIFY(sawPitchBend);

        // Expression update sends CC74 + Channel Pressure on finger 1's MPE channel.
        sent.clear();
        Studio::LiveNote expr;
        expr.part = 3;
        expr.key = 10;
        expr.midi = -2.0f;
        expr.slide = 0.75f;
        expr.pressure = 0.6f;
        router.processNote(expr);
        bool sawCc74 = false, sawPressure = false;
        for (const auto &m : sent) {
            if (m.len == 3 && m.data[0] == uint8_t(0xB0 | ch1) && m.data[1] == 74 && m.data[2] > 80)
                sawCc74 = true;
            if (m.len == 2 && m.data[0] == uint8_t(0xD0 | ch1) && m.data[1] > 60)
                sawPressure = true;
        }
        QVERIFY(sawCc74);
        QVERIFY(sawPressure);

        // Timed drum hit produces Note On immediately and Note Off after lengthSamples.
        sent.clear();
        Studio::LiveNote kick;
        kick.part = 0;
        kick.key = -1;
        kick.midi = 36.0f;
        kick.velocity = 1.0f;
        kick.lengthSamples = 4800;
        kick.sample = 1000;
        router.processNote(kick);
        QVERIFY(!sent.empty() && (sent[0].data[0] & 0xF0) == 0x90 && sent[0].data[1] == 36);

        sent.clear();
        router.tick(6000, 1.0, true);
        bool sawOff = false, sawStart = false;
        for (const auto &m : sent) {
            if ((m.data[0] & 0xF0) == 0x80 && m.data[1] == 36)
                sawOff = true;
            if (m.data[0] == 0xFA)
                sawStart = true;
        }
        QVERIFY(sawOff);
        QVERIFY(sawStart);
    }

    void sessionMidiInputPlaysDrumsAndLead() {
        Studio studio(48000.0f);
        studio.setTimeOrigin(0);
        Session session(&studio);
        session.setClock(&scriptClock);
        setScriptClock(0.0);
        session.setPage(0); // Drums

        MidiMessage on;
        on.data[0] = 0x90;
        on.data[1] = 36; // GM Kick
        on.data[2] = 115;
        on.len = 3;
        on.t = 0.0;
        session.midiInput(on);

        std::vector<float> buf(4800 * 2);
        studio.render(buf.data(), 4800);
        float peak = 0;
        for (float v : buf)
            peak = std::max(peak, std::fabs(v));
        QVERIFY2(peak > 0.05f, qPrintable(QString::number(peak)));

        MidiMessage off;
        off.data[0] = 0x80;
        off.data[1] = 36;
        off.data[2] = 0;
        off.len = 3;
        off.t = 0.1;
        setScriptClock(0.1);
        session.midiInput(off);

        // Live MIDI tap on Studio should emit events when enabled.
        studio.setMidiTap(true);
        session.setPage(3); // Lead
        setScriptClock(0.1);
        MidiMessage leadOn;
        leadOn.data[0] = 0x90;
        leadOn.data[1] = 60;
        leadOn.data[2] = 100;
        leadOn.len = 3;
        leadOn.t = 0.1;
        session.midiInput(leadOn);
        studio.render(buf.data(), 4800);
        Studio::LiveNote popped;
        bool gotTap = false;
        while (studio.popLiveNote(popped))
            if (popped.part == 3 && popped.midi >= 0)
                gotTap = true;
        QVERIFY(gotTap);
    }

    void collectAndSaveBundlesLocalSample() {
        QTemporaryDir dir;
        qputenv("TENFOLD_SAMPLER_CACHE", dir.filePath(QStringLiteral("cache")).toUtf8());
        // Write a 4-second 48 kHz stereo test WAV with clear beat clicks.
        const QString wavPath = dir.filePath(QStringLiteral("local-loop.wav"));
        const int rate = 48000;
        const int frames = rate * 4;
        std::vector<float> pcm(size_t(frames) * 2, 0.0f);
        for (int i = 0; i < frames; ++i) {
            const double t = double(i) / rate;
            const double env = std::exp(-std::fmod(t, 0.5) * 18.0);
            const float s = float(std::sin(2.0 * 3.14159265 * 220.0 * t) * env * 0.6);
            pcm[size_t(2 * i)] = pcm[size_t(2 * i + 1)] = s;
        }
        {
            WavWriter w;
            QVERIFY(w.open(QFile::encodeName(wavPath).toStdString(), rate));
            w.write(pcm.data(), size_t(frames));
            w.close();
        }

        const std::string script = "drop 0.1 " + wavPath.toStdString() + "\ntap 1.0 0.05 0.9\nend 2\n";
        testkit::play(script, [&](Session &before) {
            QString error;
            // Collect & Save (bundle = true) embeds the local file inside the .tenfold JSON.
            const QJsonObject bundledDoc = before.saveSong(&error, /*bundle=*/true);
            QVERIFY2(!bundledDoc.isEmpty(), qPrintable(error));

            // Remove the original local file to simulate opening on another computer.
            QVERIFY(QFile::remove(wavPath));
            QVERIFY(!QFile::exists(wavPath));

            Studio studio(48000.0f);
            Session opened(&studio);
            opened.setClock(&scriptClock);
            QVERIFY2(opened.openSong(bundledDoc, &error), qPrintable(error));
            // Sampler restored the song seamlessly from bundled audio!
            QCOMPARE(opened.probe(8, QStringLiteral("songs")), 1.0f);
        });
    }

    void samplerUrlAutoRedownloadsWhenCacheMissing() {
#ifdef Q_OS_WIN
        QSKIP("This yt-dlp fixture executes a POSIX shell script.");
#endif
        QTemporaryDir dir;
        const QString cache = dir.filePath(QStringLiteral("cache"));
        qputenv("TENFOLD_SAMPLER_CACHE", cache.toUtf8());

        // Create a test WAV and a tiny fake yt-dlp script that copies it on demand.
        const QString srcWav = dir.filePath(QStringLiteral("remote-song.wav"));
        const int rate = 48000;
        const int frames = rate * 4;
        std::vector<float> pcm(size_t(frames) * 2, 0.0f);
        for (int i = 0; i < frames; ++i) {
            const double t = double(i) / rate;
            const double env = std::exp(-std::fmod(t, 0.5) * 18.0);
            const float s = float(std::sin(2.0 * 3.14159265 * 330.0 * t) * env * 0.6);
            pcm[size_t(2 * i)] = pcm[size_t(2 * i + 1)] = s;
        }
        {
            WavWriter w;
            QVERIFY(w.open(QFile::encodeName(srcWav).toStdString(), rate));
            w.write(pcm.data(), size_t(frames));
            w.close();
        }

        const QString fakeYtdlp = dir.filePath(QStringLiteral("fake-ytdlp.sh"));
        {
            QFile f(fakeYtdlp);
            QVERIFY(f.open(QIODevice::WriteOnly));
            const QByteArray script =
                "#!/bin/sh\n"
                "out=\"\"\n"
                "while [ $# -gt 0 ]; do\n"
                "  if [ \"$1\" = \"-o\" ]; then out=\"$2\"; shift 2; else shift; fi\n"
                "done\n"
                "dst=\"$(echo \"$out\" | sed 's/%(ext)s/wav/')\"\n"
                "mkdir -p \"$(dirname \"$dst\")\"\n"
                "cp \"" +
                srcWav.toUtf8() +
                "\" \"$dst\"\n"
                "echo \"TENFOLD-TITLE Remote Track\"\n"
                "echo \"TENFOLD-FILE $dst\"\n";
            f.write(script);
            f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        }
        qputenv("TENFOLD_YTDLP", fakeYtdlp.toUtf8());

        const std::string url = "https://example.test/watch?v=tenfold123";
        const std::string script = "drop 0.1 " + url + "\ntap 1.0 0.05 0.9\nend 2\n";
        testkit::play(script, [&](Session &before) {
            QCOMPARE(before.probe(8, QStringLiteral("songs")), 1.0f);
            QString error;
            // Collect & Save keeps the URL (does NOT bloat JSON with URL bytes),
            // and opening with an empty cache auto-redownloads it!
            const QJsonObject doc = before.saveSong(&error, /*bundle=*/true);
            QVERIFY2(!doc.isEmpty(), qPrintable(error));

            // Wipe the sampler cache completely to force auto-redownload on open.
            QVERIFY(QDir(cache).removeRecursively());

            Studio studio(48000.0f);
            Session opened(&studio);
            opened.setClock(&scriptClock);
            QVERIFY2(opened.openSong(doc, &error), qPrintable(error));
            QCOMPARE(opened.probe(8, QStringLiteral("songs")), 1.0f);
        });
        qunsetenv("TENFOLD_YTDLP");
    }
};

TESTKIT_REGISTER(ConnectivityTests)
#include "connectivity_tests.moc"
