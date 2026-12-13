#include "backend.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QUrl>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <chrono>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <ctime>

#include "console.h"
#include "export.h"
#include "offline.h"
#include "rotationeditor.h"
#include "visualizer.h"

using namespace tf;

Backend::Backend(bool live, QObject *parent) : QObject(parent), m_simulated(!live) {
    m_studio = std::make_unique<Studio>(48000.0f);
    m_audio = platform::openAudio(m_studio.get());
    m_session = std::make_unique<Session>(m_studio.get());
    m_touch = platform::openPad(m_session.get());
    m_midi = platform::openMidi();
    m_midiRouter = std::make_unique<MidiRouter>([this](const MidiMessage &m) {
        if (m_midi)
            m_midi->send(m);
    });
    m_link = std::make_unique<LinkEngine>(20808, m_session->view().bpm);
    m_picker = platform::filePicker([this](const QString &why) { m_session->say(why); });
    m_songs = std::make_unique<SongFiles>(m_session.get(), m_picker.get());
    m_session->setFilePicker(m_picker.get());
    m_session->setClipboard([] { return QGuiApplication::clipboard()->text(); });
    m_session->setUrlOpener([](const QString &url) { QDesktopServices::openUrl(QUrl(url)); });
    m_exportFolder = QDir(QStandardPaths::writableLocation(QStandardPaths::MusicLocation)).filePath(
        QStringLiteral("tenfold/exports"));

    if (!live) {
        m_session->setClock(&scriptClock);
        // A screenshot neither keeps nor offers a song of its own.
        m_songs->setAutosavePath({});
        m_session->setStartOverBackup({});
    }

    if (live) {
        // Load persisted preferences from ~/.config/tenfold/settings.json.
        m_settings.load();
        if (!m_settings.exportFolder.isEmpty())
            m_exportFolder = m_settings.exportFolder;
        if (!m_settings.trackpad.isEmpty())
            m_touch->selectDevice(m_settings.trackpad.toStdString());
        if (m_settings.contactLearned > 0 && m_settings.contactFingerSize > 0.0f) {
            m_touch->setCalibration(
                {m_settings.contactFingerSize, m_settings.contactPressureTypical, m_settings.contactLearned});
        }
        {
            std::lock_guard lock(m_session->lock());
            if (auto *vp = m_session->visual()) {
                vp->setQuality(m_settings.visualQuality);
                vp->setCrt(m_settings.visualCrt);
            }
        }
        m_audio->configure(m_settings.audioOutput.toStdString(), m_settings.audioInput.toStdString(),
                           m_settings.audioBuffer);

        // Opt-in Space/take debug log: set TENFOLD_DEBUG_LOG=1 to write
        // ~/.cache/tenfold/debug.log (avoids background disk I/O in normal play).
        const QString dbg = qEnvironmentVariable("TENFOLD_DEBUG_LOG").trimmed();
        if (!dbg.isEmpty() && dbg != QLatin1String("0")) {
            const QString cache = QDir::homePath() + "/.cache/tenfold";
            QDir().mkpath(cache);
            m_session->setDebugLog(cache + "/debug.log");
        }
        m_audio->start();

        m_link->setStartStopSync(m_settings.linkStartStopSync);
        if (m_settings.linkEnabled)
            m_link->setEnabled(true);
        applyMidiSettings();
    }

    if (live) {
        m_session->setAskStartOver(true); // the window's dialog confirms it
        // The newcomer's window or everything, as the player left it (it
        // only ever opens). A first start is a newcomer's, with a style to
        // pick; a player who has used tenfold before (a song kept at quit)
        // starts with everything out, and is never asked for a style.
        QSettings settings;
        const bool known = !m_songs->autosavePath().isEmpty() && QFile::exists(m_songs->autosavePath());
        const int level = settings.value(QStringLiteral("level"), known ? 2 : 0).toInt();
        m_session->setLevel(level);
        m_savedLevel = m_session->level();
        m_welcome = m_session->level() == 0 && !settings.value(QStringLiteral("welcomed"), known).toBool();
        // What NEXT has already shown (a page's sounds, every instrument):
        // once, not each run.
        m_savedBrowsed = settings.value(QStringLiteral("browsedSounds"), known).toBool();
        m_savedAllParts = settings.value(QStringLiteral("sawAllParts"), known).toBool();
        m_session->setBrowsedSounds(m_savedBrowsed);
        m_session->setSawAllParts(m_savedAllParts);
    }

    if (live) {
        m_tickerRun = true;
        m_ticker = std::thread([this] {
            while (m_tickerRun.load()) {
                m_session->idle(monotonicSeconds());
                if (m_studio->midiTap()) {
                    std::lock_guard lock(m_midiLock);
                    Studio::LiveNote ev;
                    while (m_studio->popLiveNote(ev))
                        m_midiRouter->processNote(ev);
                    const StudioView &v = m_session->view();
                    bool anyPlaying = false;
                    for (int p = 0; p < v.partCount; ++p)
                        anyPlaying |= v.parts[p].playing >= 0;
                    m_midiRouter->tick(m_studio->samples(), v.beat, anyPlaying && !m_session->paused());
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(4));
            }
        });
    }

    m_timer.setInterval(16);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &Backend::tick);
    m_timer.start();
}

Backend::~Backend() { shutdown(); }

// --- export -------------------------------------------------------------------

QStringList Backend::exportParts() const {
    QStringList out;
    const StudioView &v = m_session->view();
    for (int p = 0; p < m_session->partCount() && p < v.partCount; ++p) {
        bool any = false;
        for (const ClipView &c : v.parts[p].clips)
            any |= c.state != ClipView::Empty;
        if (any)
            out << m_session->pageName(p);
    }
    return out;
}

int Backend::loopBars() const {
    // The longest loop playing, in whole bars: one pass of everything.
    const StudioView &v = m_session->view();
    float beats = 0;
    for (int p = 0; p < v.partCount; ++p)
        if (v.parts[p].playing >= 0)
            beats = std::max(beats, v.parts[p].clips[v.parts[p].playing].lengthBeats);
    return std::max(4, int(std::ceil(beats / 4.0f - 1e-3f)));
}

QString Backend::exportStatus() const {
    std::lock_guard lock(m_exportLock);
    return exporting() ? m_exportWhat : m_exportResult;
}

QString Backend::defaultExportPrefix() const {
    if (m_settings.exportPrefixStyle == QLatin1String("none"))
        return {};
    if (m_settings.exportPrefixStyle == QLatin1String("song")) {
        const QString p = m_songs ? m_songs->path() : QString();
        if (!p.isEmpty())
            return QFileInfo(p).completeBaseName() + QStringLiteral(" - ");
        return QStringLiteral("tenfold ");
    }
    return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH.mm "));
}

void Backend::openExportFolder() {
    if (!m_exportedFolder.isEmpty())
        QDesktopServices::openUrl(QUrl::fromLocalFile(m_exportedFolder));
}

void Backend::setExportFolder(const QString &folder) {
    if (folder.isEmpty())
        return;
    m_exportFolder = folder;
    m_settings.exportFolder = folder;
    saveSettings();
    emit exportChanged();
    emit settingsChanged();
}

void Backend::pickExportFolder() {
    m_picker->pickFolder(tr("Export to folder"), m_exportFolder, [this](const QString &folder) { setExportFolder(folder); });
}

bool Backend::startExport(const QVariantMap &in) {
    if (exporting())
        return false;
    QString error;
    // The song as Ctrl+S would save it, read here; the render is the
    // export thread's, in a studio of its own, while this one plays on.
    const QJsonObject doc = m_session->saveSong(&error);
    if (doc.isEmpty()) {
        std::lock_guard lock(m_exportLock);
        m_exportResult = error;
        emit exportChanged();
        return false;
    }
    ExportOptions o;
    o.folder = in.value(QStringLiteral("folder"), m_exportFolder).toString();
    o.prefix = in.value(QStringLiteral("prefix")).toString();
    o.rate = m_studio->sampleRate();
    o.song = in.value(QStringLiteral("song"), true).toBool();
    o.bars = in.value(QStringLiteral("bars"), 8).toInt();
    o.parts = in.value(QStringLiteral("parts")).toStringList();
    o.voices = in.value(QStringLiteral("voices"), false).toBool();
    o.mix = in.value(QStringLiteral("mix"), true).toBool();
    o.midi = in.value(QStringLiteral("midi"), true).toBool();
    o.tails = in.value(QStringLiteral("tails"), true).toBool();
    o.preFader = in.value(QStringLiteral("preFader"), false).toBool();
    o.master = in.value(QStringLiteral("master"), true).toBool();
    if (o.parts.isEmpty() && !o.mix) {
        std::lock_guard lock(m_exportLock);
        m_exportResult = tr("Nothing chosen to export");
        emit exportChanged();
        return false;
    }
    if (o.parts.isEmpty())
        o.parts << QStringLiteral("-"); // no part, the mix alone
    m_exportCancel = false;
    m_exportFinished = false;
    m_exportFraction = 0;
    m_exportedFolder.clear();
    {
        std::lock_guard lock(m_exportLock);
        m_exportWhat = tr("Getting ready");
        m_exportResult.clear();
    }
    m_exportThread = std::thread([this, doc, o] {
        const ExportResult r = exportSong(doc, o, &m_exportCancel, [this](double f, const QString &what) {
            m_exportFraction = f;
            std::lock_guard lock(m_exportLock);
            m_exportWhat = what;
        });
        {
            std::lock_guard lock(m_exportLock);
            if (r.cancelled)
                m_exportResult = tr("Export cancelled; nothing was kept");
            else if (!r.ok)
                m_exportResult = tr("Not exported: %1").arg(r.error);
            else
                m_exportResult = tr("%n file(s) in %1", nullptr, int(r.files.size())).arg(r.folder) +
                                 (r.notes.isEmpty() ? QString() : QStringLiteral(" (") + r.notes.join(QStringLiteral("; ")) + QLatin1Char(')'));
        }
        {
            std::lock_guard lock(m_exportLock);
            m_exportWrote = r.ok ? r.folder : QString();
        }
        m_exportFinished = true;
    });
    emit exportChanged();
    return true;
}

void Backend::finishExport() {
    if (m_exportThread.joinable())
        m_exportThread.join();
    m_exportFinished = false;
    QString said;
    {
        std::lock_guard lock(m_exportLock);
        said = m_exportResult;
        m_exportedFolder = m_exportWrote;
    }
    m_session->say(said);
    emit exportChanged();
}

// Where a recording went is worth a glance, not a place in the bar for
// good: it goes after five seconds (the tutorial still has it).
void Backend::noteSaved(const QString &path) {
    m_savedNotice = path;
    if (!m_savedTimer.isActive() && m_savedTimer.interval() != 5000) {
        m_savedTimer.setSingleShot(true);
        m_savedTimer.setInterval(5000);
        connect(&m_savedTimer, &QTimer::timeout, this, [this] {
            m_savedNotice.clear();
            emit changed();
        });
    }
    m_savedTimer.start();
}

void Backend::setVisualizer(Visualizer *visual, QQmlEngine *engine) {
    m_visual = visual;
    m_video = std::make_unique<VideoRecorder>(engine, visual, m_studio.get());
    connect(m_video.get(), &VideoRecorder::done, this, [this](const QString &mp4, const QString &error) {
        if (!mp4.isEmpty()) {
            m_lastRecording = mp4;
            noteSaved(mp4);
        } else {
            m_session->say(tr("No video: %1").arg(error));
        }
        emit changed();
    });
}

void Backend::shutdown() {
    if (m_shutDown)
        return;
    m_shutDown = true;
    // Kept before the audio stops: the clips are copied out of the studio
    // by the audio thread.
    if (!m_simulated) {
        saveSettings();
        m_songs->autosave();
    }
    m_tickerRun = false;
    if (m_ticker.joinable())
        m_ticker.join();
    if (m_link)
        m_link->setEnabled(false);
    m_studio->setMidiTap(false);
    if (m_midi) {
        {
            std::lock_guard lock(m_midiLock);
            if (m_midiRouter)
                m_midiRouter->allNotesOff();
        }
        m_midi->closeInput();
        m_midi->closeOutput();
    }
    m_exportCancel = true;
    if (m_exportThread.joinable())
        m_exportThread.join();
    stopRecording();
    // Waits for a video still being muxed, while the picture's engine is
    // still there.
    m_video.reset();
    if (m_touch)
        m_touch->stop();
    m_audio->stop();
}

int Backend::padState() const {
    if (m_simulated)
        return m_simulatedPad;
    if (!m_touch->found())
        return Failed;
    switch (m_touch->status()) {
    case Pad::Idle: return Idle;
    case Pad::Starting: return Starting;
    case Pad::Ready: return m_wantPlay ? Starting : Ready;
    case Pad::Grabbed: return Playing;
    case Pad::Failed: return Failed;
    }
    return Idle;
}

QString Backend::error() const {
    if (!m_touch->found())
        return tr("No trackpad found.");
    return QString::fromStdString(m_touch->error());
}

QString Backend::padName() const { return QString::fromStdString(m_touch->name()); }

bool Backend::padNeedsPassword() const {
    return !m_simulated && m_touch->needsPermission();
}

void Backend::setPage(int page) {
    m_session->setPage(page);
    if (m_session->page() != m_lastPage) {
        m_lastPage = m_session->page();
        emit pageChanged();
    }
}

QStringList Backend::pageNames() const {
    QStringList l;
    for (int i = 0; i < m_session->pageCount(); ++i)
        l << m_session->pageName(i);
    return l;
}

QStringList Backend::pageKeys() const {
    QStringList l;
    for (int i = 0; i < m_session->pageCount(); ++i)
        l << m_session->pageKey(i);
    return l;
}

bool Backend::drop(const QString &what) {
    // A dragged file arrives as a file:// URL; a link stays as it is.
    const QUrl url(what.trimmed());
    const QString given = url.isLocalFile() ? url.toLocalFile() : what.trimmed();
    if (given.isEmpty())
        return false;
    const bool taken = m_session->drop(given);
    if (!taken)
        m_session->say(tr("Nothing here takes that: drop a sound file, or paste a link to a song"));
    if (m_session->page() != m_lastPage) {
        m_lastPage = m_session->page();
        emit pageChanged();
    }
    return taken;
}

void Backend::paste() {
    const QString text = QGuiApplication::clipboard()->text().trimmed();
    if (text.isEmpty()) {
        m_session->say(tr("Nothing to paste: copy a link to a song, or a sound file's path"));
        return;
    }
    const bool taken = m_session->pasteText(text);
    if (!taken)
        m_session->say(tr("Nothing here takes that: drop a sound file, or paste a link to a song"));
    if (m_session->page() != m_lastPage) {
        m_lastPage = m_session->page();
        emit pageChanged();
    }
}

QStringList Backend::pageBlurbs() const {
    QStringList l;
    for (int i = 0; i < m_session->pageCount(); ++i)
        l << m_session->pageBlurb(i);
    return l;
}

QVariantList Backend::pageColors() const {
    QVariantList l;
    for (int i = 0; i < m_session->pageCount(); ++i)
        l << m_session->pageColor(i);
    return l;
}

QVariantList Backend::pagesPlaying() const {
    QVariantList l;
    const StudioView &v = m_session->view();
    for (int i = 0; i < m_session->pageCount(); ++i)
        l << (i < v.partCount && v.parts[i].playing >= 0);
    return l;
}

QVariantList Backend::pagesSilenced() const {
    QVariantList l;
    const StudioView &v = m_session->view();
    bool anySolo = false;
    for (int i = 0; i < v.partCount; ++i)
        anySolo |= v.parts[i].channel.value[Solo] > 0.5f;
    for (int i = 0; i < m_session->pageCount(); ++i) {
        QString why;
        if (i < v.partCount) {
            const float *ch = v.parts[i].channel.value;
            if (ch[Mute] > 0.5f)
                why = tr("muted");
            else if (anySolo && ch[Solo] < 0.5f)
                why = tr("solo elsewhere");
            else if (ch[Gain] < 0.02f)
                why = tr("level down");
        }
        l << why;
    }
    return l;
}

QString Backend::key() const { return QString::fromUtf8(Tuning::noteName(m_session->view().root)); }

QString Backend::mode() const {
    const StudioView &v = m_session->view();
    const ScaleFamily &f = family(v.family);
    return QString::fromUtf8(f.modeNames[std::clamp(v.brightness, 0, f.modeCount - 1)]);
}

QString Backend::chord() const {
    // The chord of the moment, as a roman numeral of the key.
    static const char *numerals[] = {"I", "II", "III", "IV", "V", "VI", "VII"};
    const StudioView &v = m_session->view();
    const int r = ((v.chordRoot % 7) + 7) % 7;
    return QString::fromLatin1(numerals[r]);
}

int Backend::clips() const {
    int n = 0;
    const StudioView &v = m_session->view();
    for (int p = 0; p < v.partCount; ++p)
        n += v.parts[p].playing >= 0;
    return n;
}

int Backend::voices() const {
    int n = 0;
    const StudioView &v = m_session->view();
    for (int p = 0; p < v.partCount; ++p)
        n += v.parts[p].voices;
    return n;
}

bool Backend::sendKey(int key, int modifiers, bool down, bool repeat, const QString &text) {
    const int shortcutModifiers = Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier;
    if (m_rotationsOpen && key == Qt::Key_Space && !(modifiers & shortcutModifiers)) {
        if (down && !repeat)
            editRotation("capture", 0, 0);
        return true;
    }
    if (m_rotationsOpen && key == Qt::Key_Z && (modifiers & Qt::ControlModifier)) {
        const bool redo = modifiers & Qt::ShiftModifier;
        if (!(redo ? m_rotations->redo : m_rotations->undo).empty()) {
            if (down && !repeat)
                editRotation(redo ? "redo" : "undo", 0, 0);
            return true;
        }
        // Further undo belongs to the session (takes made before the editor).
        if (down)
            showRotations(false);
    }
    KeyEvent k;
    k.key = key;
    k.modifiers = modifiers;
    k.down = down;
    k.repeat = repeat;
    k.text = text;
    const bool used = m_session->key(k);
    if (m_session->page() != m_lastPage) {
        m_lastPage = m_session->page();
        emit pageChanged();
    }
    return used;
}

QVariantList Backend::tutorialChecks() const {
    QVariantList l;
    const Tutorial &t = m_session->tutorial();
    for (int i = 0; i < int(t.step().checks.size()); ++i) {
        QVariantMap m;
        m["label"] = t.step().checks[size_t(i)].label;
        m["done"] = t.checked(i);
        l << m;
    }
    return l;
}

// Each chapter in the colour of the page it happens on.
QVariantList Backend::tutorialChapterColors() const {
    QVariantList l;
    const Tutorial &t = m_session->tutorial();
    QString last;
    for (int i = 0; i < t.count(); ++i)
        if (t.step(i).chapter != last) {
            last = t.step(i).chapter;
            l << m_session->pageColor(t.step(i).page);
        }
    return l;
}

// Each may change the page: the tabs and the guide follow.
void Backend::toggleTutorial() {
    m_session->toggleTutorial();
    tick();
}
void Backend::tutorialNext() {
    m_session->tutorialNext();
    tick();
}
void Backend::tutorialBack() {
    m_session->tutorialBack();
    tick();
}

double Backend::latencyMs() const {
    const int q = m_audio->quantum();
    return q > 0 ? 1000.0 * q / m_audio->rate() : 0;
}

double Backend::recordSeconds() const { return m_recording ? m_recordClock.elapsed() / 1000.0 : 0; }

void Backend::play() {
    m_pausedByFocus = false;
    take();
}

void Backend::take() {
    if (!m_touch->found())
        return;
    m_wantPlay = true;
    if (m_touch->status() == Pad::Idle || m_touch->status() == Pad::Failed) {
        m_touch->stop();
        m_touch->start();
    }
    m_touch->grab(true);
    emit changed();
}

void Backend::giveBack() {
    m_pausedByFocus = false;
    release();
}

void Backend::release() {
    m_wantPlay = false;
    m_touch->grab(false);
    emit changed();
}

bool Backend::closeMenu() {
    return m_session->closeMenu();
}

void Backend::togglePlay() {
    if (m_touch->status() == Pad::Grabbed || m_wantPlay)
        giveBack();
    else
        play();
}

void Backend::escape() {
    const bool taken = !m_simulated && (m_touch->status() == Pad::Grabbed || m_wantPlay);
    if (m_session->escape(taken) == Session::Escaped::Pad)
        giveBack();
    tick();
}

void Backend::windowActive(bool active) {
    // Never keep the pad from the rest of the desktop when tenfold isn't in
    // front: a grabbed pad with no window to answer to would leave the user
    // without a pointer.
    // Taken again when it's back in front: until then the pad is away (the
    // status line says so).
    m_inFront = active;
    if (!active && (m_wantPlay || m_touch->status() == Pad::Grabbed)) {
        m_pausedByFocus = true;
        release();
    } else if (active && m_pausedByFocus) {
        take();
    }
}

void Backend::toggleRecording() {
    if (m_recording) {
        stopRecording();
        emit changed();
        return;
    }
    QString dir = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
    if (dir.isEmpty())
        dir = QDir::homePath();
    dir += "/tenfold";
    QDir().mkpath(dir);
    m_recordPath = dir + "/tenfold-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".wav";
    m_recorderRun = true;
    m_recording = true;
    m_recordClock.start();
    m_studio->setRecording(true);
    m_recorder = std::thread([this] { recorderLoop(); });
    m_session->setMixRecording(true);
    emit changed();
}

void Backend::toggleVideoRecording() {
    if (m_recording) {
        toggleRecording();
        return;
    }
    if (!m_video || video::findFfmpeg().isEmpty()) {
        // The sound is recorded anyway: the take isn't lost to a missing tool.
        m_session->say(tr("Video needs ffmpeg: recording the sound only"));
        toggleRecording();
        return;
    }
    toggleRecording();
    QString error;
    m_recordingVideo = m_video->start(m_recordPath, &error);
    if (!m_recordingVideo)
        m_session->say(tr("No video (%1): recording the sound only").arg(error));
    emit changed();
}

void Backend::recorderLoop() {
    // Written beside the target and renamed into place when finished, so a
    // half-written file never sits under the final name.
    const std::string part = (m_recordPath + ".part").toStdString();
    WavWriter wav;
    if (!wav.open(part, int(m_studio->sampleRate()))) {
        m_recorderRun = false;
        return;
    }
    std::vector<float> buf(48000 * 2);
    for (;;) {
        const bool more = m_recorderRun.load();
        size_t n;
        while ((n = m_studio->drainRecording(buf.data(), 48000)) > 0)
            wav.write(buf.data(), n);
        if (!more)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    }
    wav.close();
    QFile::remove(m_recordPath);
    QFile::rename(QString::fromStdString(part), m_recordPath);
}

void Backend::stopRecording() {
    if (!m_recording)
        return;
    m_studio->setRecording(false);
    m_recorderRun = false;
    if (m_recorder.joinable())
        m_recorder.join();
    m_recording = false;
    m_lastRecording = m_recordPath;
    noteSaved(m_recordPath);
    m_session->setMixRecording(false);
    // The WAV is whole now: the video catches up to its length and is
    // muxed with it (done() says where it went).
    if (m_recordingVideo && m_video) {
        m_recordingVideo = false;
        m_video->stop();
        m_session->say(tr("Saving the video…"));
    }
}

void Backend::tick() {
    if (!m_simulated) {
        // Let held-back lifts through even when the pad has gone quiet.
        m_session->idle(monotonicSeconds());
        // Periodically rescan for hot-plugged trackpads while not grabbed (~2s).
        if (++m_rescanTicks >= 120) {
            m_rescanTicks = 0;
            if (m_touch && m_touch->status() != Pad::Grabbed && m_touch->rescan())
                emit settingsChanged();
        }
    }
    m_session->refresh();
    if (m_rotationsOpen)
        trackRotations();
    if (!m_simulated)
        syncLink();
    // Mirror Visual page Q/C toggles back into persisted defaults.
    if (!m_simulated) {
        int vq = m_settings.visualQuality;
        bool vc = m_settings.visualCrt;
        {
            std::lock_guard lock(m_session->lock());
            if (auto *vp = m_session->visual()) {
                vq = vp->state().settings.quality;
                vc = vp->state().settings.crt;
            }
        }
        if (vq != m_settings.visualQuality || vc != m_settings.visualCrt) {
            m_settings.visualQuality = vq;
            m_settings.visualCrt = vc;
            saveSettings();
            emit settingsChanged();
        }
    }
    if (m_exportFinished.load())
        finishExport();
    else if (exporting())
        emit exportChanged();
    // Back in front and taken again: no longer away, so a pad lost from
    // here on is waiting for its button again.
    if (m_pausedByFocus && m_inFront && m_touch->status() == Pad::Grabbed)
        m_pausedByFocus = false;
    if (m_visual)
        m_visual->stepLive();
    uint32_t seq = 0;
    const QString n = m_session->notice(&seq);
    if (seq != m_noticeSeq) {
        m_noticeSeq = seq;
        m_notice = n;
        emit noticeChanged();
    }
    if (m_session->page() != m_lastPage) {
        m_lastPage = m_session->page();
        emit pageChanged();
    }
    if (m_session->takeSoundsAsked())
        emit soundsAsked();
    if (m_session->takeAllPartsAsked())
        emit allPartsAsked();
    if (m_session->takeStartOverWanted())
        emit startOverAsked();
    if (!m_simulated && (m_session->browsedSounds() != m_savedBrowsed || m_session->sawAllParts() != m_savedAllParts)) {
        m_savedBrowsed = m_session->browsedSounds();
        m_savedAllParts = m_session->sawAllParts();
        QSettings settings;
        settings.setValue(QStringLiteral("browsedSounds"), m_savedBrowsed);
        settings.setValue(QStringLiteral("sawAllParts"), m_savedAllParts);
    }
    // The band's fold opens the level from the pad itself: kept, as the
    // window's own choice is.
    if (!m_simulated && m_session->level() != m_savedLevel) {
        m_savedLevel = m_session->level();
        QSettings().setValue(QStringLiteral("level"), m_savedLevel);
    }
    emit frame();
    emit changed();
}

bool Backend::simulate(const std::string &script, double until, std::string *error) {
    ScriptPlayer player;
    if (!player.load(script, error))
        return false;
    until = std::min(until, player.end());
    m_studio->setTimeOrigin(0);
    std::vector<float> buf(384 * 2);
    for (int tick = 0;; ++tick) {
        const double t = tick / 125.0;
        if (t > until)
            break;
        m_session->refresh();
        player.tick(t, *m_session);
        m_studio->render(buf.data(), 384);
    }
    setScriptClock(until);
    this->tick();
    return true;
}

QImage IconProvider::requestImage(const QString &id, QSize *size, const QSize &requested) {
    // Drawn three times over and scaled down by the text: crisp at any scale.
    const QStringList parts = id.split('/');
    const int px = std::clamp(requested.height() > 0 ? requested.height() : 16, 6, 128) * 3;
    QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
    img.fill(Qt::transparent);
    if (parts.size() == 2) {
        bool ok = false;
        const uint code = parts[0].toUInt(&ok, 16);
        const QColor color(QLatin1Char('#') + parts[1]);
        if (ok && color.isValid()) {
            QPainter p(&img);
            tf::console::drawIcon(p, QChar(char16_t(code)), QRectF(0, 0, px, px), color);
        }
    }
    if (size)
        *size = img.size();
    return img;
}

bool Backend::hasIcons(const QString &text) const {
    for (const QChar c : text)
        if (tf::console::isIcon(c))
            return true;
    return false;
}

QString Backend::rich(const QString &text, const QColor &color, int px) const {
    // An icon is as tall as a capital, set in the middle of the line.
    const int size = std::max(6, int(std::lround(px * 0.82)));
    const QString hex = color.name(QColor::HexRgb).mid(1);
    QString out;
    for (const QChar c : text) {
        if (tf::console::isIcon(c)) {
            out += QStringLiteral("<img src=\"image://icon/%1/%2\" width=\"%3\" height=\"%3\" align=\"middle\">")
                       .arg(QString::number(c.unicode(), 16), hex)
                       .arg(size);
        } else if (c == QLatin1Char('&')) {
            out += QStringLiteral("&amp;");
        } else if (c == QLatin1Char('<')) {
            out += QStringLiteral("&lt;");
        } else if (c == QLatin1Char('>')) {
            out += QStringLiteral("&gt;");
        } else if (c == QLatin1Char('\n')) {
            out += QStringLiteral("<br>");
        } else {
            out += c;
        }
    }
    return out;
}

void Backend::setUiLevel(int level) {
    m_session->setLevel(level);
    if (!m_simulated && m_session->level() != m_savedLevel) {
        m_savedLevel = m_session->level();
        QSettings().setValue(QStringLiteral("level"), m_savedLevel);
    }
    emit changed();
}

void Backend::endWelcome(int style) {
    if (style >= 0)
        m_session->applyStyle(style);
    m_welcome = false;
    if (!m_simulated)
        QSettings().setValue(QStringLiteral("welcomed"), true);
    emit changed();
    emit pageChanged(); // the sounds chosen show in the browser
}

QStringList Backend::soundNames() const {
    QStringList out;
    for (const auto &c : m_session->soundChoices())
        out << c.name;
    return out;
}

QStringList Backend::soundWhats() const {
    QStringList out;
    for (const auto &c : m_session->soundChoices())
        out << c.what;
    return out;
}

QStringList Backend::styleNames() const {
    QStringList out;
    for (const auto &s : tf::Session::styles())
        out << QString::fromUtf8(s.name);
    return out;
}

QStringList Backend::styleWhats() const {
    QStringList out;
    for (const auto &s : tf::Session::styles())
        out << QString::fromUtf8(s.what);
    return out;
}

QVariantList Backend::styleDetails() const {
    QVariantList out;
    for (const auto &s : tf::Session::styles()) {
        QVariantMap m;
        m[QStringLiteral("bpm")] = s.bpm;
        QStringList sounds;
        for (int i = 0; i < 4; ++i) // drums, bass, chords, lead
            sounds << QString::fromUtf8(s.sounds[i]);
        m[QStringLiteral("sounds")] = sounds;
        out << m;
    }
    return out;
}

QVariantList Backend::partLoops() const {
    QVariantList out;
    for (const auto &l : m_session->loopSummary()) {
        QVariantMap m;
        m[QStringLiteral("page")] = l.page;
        m[QStringLiteral("loops")] = l.loops;
        m[QStringLiteral("beats")] = l.beats;
        m[QStringLiteral("playing")] = l.playing;
        m[QStringLiteral("queued")] = l.queued;
        out << m;
    }
    return out;
}

QImage SoundPictureProvider::requestImage(const QString &id, QSize *size, const QSize &requested) {
    // <page>/<index>/<w>x<h>: drawn for the page showing (the browser shows
    // only its own page's sounds).
    const QStringList parts = id.split(QLatin1Char('/'));
    const int index = parts.value(1).toInt();
    QSize want(360, 200);
    const QStringList wh = parts.value(2).split(QLatin1Char('x'));
    if (wh.size() == 2 && wh[0].toInt() > 0 && wh[1].toInt() > 0)
        want = QSize(wh[0].toInt(), wh[1].toInt());
    if (requested.isValid() && !requested.isEmpty())
        want = requested;
    // Drawn three times the size and scaled down: a miniature of the page,
    // its words and lines in proportion rather than crowding a small pad.
    QImage image = m_backend->session()->soundPicture(index, want * 3);
    if (!image.isNull())
        image = image.scaled(want, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (size)
        *size = image.size();
    return image;
}

// --- settings, hardware pickers, Link & MIDI ---------------------------------

static QVariantList toDeviceList(const std::vector<DeviceInfo> &devs) {
    QVariantList out;
    for (const auto &d : devs) {
        QVariantMap m;
        m[QStringLiteral("id")] = QString::fromStdString(d.id);
        m[QStringLiteral("name")] = QString::fromStdString(d.name);
        m[QStringLiteral("isDefault")] = d.isDefault;
        out << m;
    }
    return out;
}

void Backend::saveSettings() {
    if (m_simulated)
        return;
    if (m_touch) {
        const auto cal = m_touch->calibration();
        if (cal.learned > 0 && cal.fingerSize > 0.0f) {
            m_settings.contactFingerSize = cal.fingerSize;
            m_settings.contactPressureTypical = cal.pressureTypical;
            m_settings.contactLearned = cal.learned;
        }
    }
    m_settings.exportFolder = m_exportFolder;
    m_settings.save();
}

QVariantList Backend::audioOutputs() const {
    return m_audio ? toDeviceList(m_audio->listOutputs()) : QVariantList{};
}

QVariantList Backend::audioInputs() const {
    return m_audio ? toDeviceList(m_audio->listInputs()) : QVariantList{};
}

void Backend::setAudioConfig(const QString &outputId, const QString &inputId, int bufferFrames) {
    const int q = AppSettings::clampBuffer(bufferFrames);
    m_settings.audioOutput = outputId;
    m_settings.audioInput = inputId;
    m_settings.audioBuffer = q;
    if (m_audio && !m_simulated) {
        if (!m_audio->configure(outputId.toStdString(), inputId.toStdString(), q))
            m_session->say(tr("Audio error: %1").arg(QString::fromStdString(m_audio->error())));
        else
            m_session->say(tr("Audio: %1 frames (%2 ms)").arg(q).arg(1000.0 * q / m_studio->sampleRate(), 0, 'f', 1));
    }
    saveSettings();
    emit settingsChanged();
    emit changed();
}

QVariantList Backend::trackpads() const {
    QVariantList out;
    QVariantMap autoEntry;
    autoEntry[QStringLiteral("id")] = QString();
    autoEntry[QStringLiteral("name")] = tr("Auto (built-in first)");
    autoEntry[QStringLiteral("isDefault")] = true;
    out << autoEntry;
    if (m_touch) {
        for (const auto &d : m_touch->listDevices()) {
            QVariantMap m;
            m[QStringLiteral("id")] = QString::fromStdString(d.id);
            m[QStringLiteral("name")] = QString::fromStdString(d.name);
            m[QStringLiteral("isDefault")] = d.isDefault;
            out << m;
        }
    }
    return out;
}

void Backend::selectTrackpad(const QString &id) {
    m_settings.trackpad = id;
    if (m_touch && !m_simulated) {
        m_touch->selectDevice(id.toStdString());
        m_session->say(tr("Trackpad: %1").arg(id.isEmpty() ? tr("Auto") : QString::fromStdString(m_touch->name())));
    }
    saveSettings();
    emit settingsChanged();
    emit changed();
}

bool Backend::contactCalibrated() const {
    if (!m_touch)
        return false;
    const auto c = m_touch->calibration();
    return c.learned >= 3 && c.fingerSize > 0.0f;
}

QString Backend::contactCalibrationText() const {
    if (!m_touch)
        return tr("Not calibrated yet");
    const auto c = m_touch->calibration();
    if (c.learned < 3 || c.fingerSize <= 0.0f)
        return tr("Learning from your touches…");
    return tr("Calibrated (%1 touches · size %2)").arg(c.learned).arg(double(c.fingerSize), 0, 'f', 1);
}

void Backend::resetContactCalibration() {
    if (m_touch)
        m_touch->setCalibration({});
    m_settings.contactFingerSize = 0.0f;
    m_settings.contactPressureTypical = 0.0f;
    m_settings.contactLearned = 0;
    saveSettings();
    m_session->say(tr("Trackpad calibration reset"));
    emit settingsChanged();
}

bool Backend::canInstallPadRule() const {
    return !m_simulated && padNeedsPassword() && platform::canInstallPadRule();
}

void Backend::installPadRule() {
    if (m_simulated)
        return;
    std::string err;
    if (platform::installPadRule(&err)) {
        if (m_touch)
            m_touch->rescan();
        m_session->say(tr("Touchpad permission rule installed — no more password prompts"));
    } else {
        m_session->say(QString::fromStdString(err.empty() ? "Could not install touchpad rule" : err));
    }
    emit changed();
    emit settingsChanged();
}

bool Backend::needsAccessibility() const {
    return !m_simulated && platform::needsAccessibilityPermission();
}

void Backend::openAccessibilitySettings() {
    platform::openAccessibilitySettings();
    m_session->say(tr("Enable tenfold under Privacy & Security › Accessibility"));
}

void Backend::setExportPrefixStyle(const QString &style) {
    m_settings.exportPrefixStyle = AppSettings::normalizePrefixStyle(style);
    saveSettings();
    emit settingsChanged();
    emit exportChanged();
}

void Backend::setVisualQuality(int quality) {
    m_settings.visualQuality = std::clamp(quality, 0, 3);
    {
        std::lock_guard lock(m_session->lock());
        if (auto *vp = m_session->visual())
            vp->setQuality(m_settings.visualQuality);
    }
    saveSettings();
    emit settingsChanged();
}

void Backend::setVisualCrt(bool on) {
    m_settings.visualCrt = on;
    {
        std::lock_guard lock(m_session->lock());
        if (auto *vp = m_session->visual())
            vp->setCrt(on);
    }
    saveSettings();
    emit settingsChanged();
}

void Backend::setLinkEnabled(bool on) {
    m_settings.linkEnabled = on;
    if (m_link && !m_simulated) {
        m_link->setTempo(m_session->view().bpm);
        m_link->setEnabled(on);
        const auto st = m_link->state();
        m_lastLinkTempoSeq = st.tempoSeq;
        m_lastLinkStartStopSeq = st.startStopSeq;
        m_session->say(on ? tr("Ableton Link on") : tr("Ableton Link off"));
    }
    saveSettings();
    emit settingsChanged();
    emit changed();
}

void Backend::setLinkStartStopSync(bool on) {
    m_settings.linkStartStopSync = on;
    if (m_link)
        m_link->setStartStopSync(on);
    saveSettings();
    emit settingsChanged();
}

int Backend::linkPeers() const {
    return (m_link && m_settings.linkEnabled) ? m_link->state().peers : 0;
}

QString Backend::linkStatus() const {
    if (!m_settings.linkEnabled || !m_link)
        return tr("Off");
    const auto st = m_link->state();
    if (!st.error.empty())
        return QString::fromStdString(st.error);
    if (st.peers == 0)
        return tr("Listening · 0 peers · %1 BPM").arg(st.bpm, 0, 'f', 1);
    return tr("%n peer(s) · %1 BPM", nullptr, st.peers).arg(st.bpm, 0, 'f', 1);
}

void Backend::syncLink() {
    if (!m_link || !m_settings.linkEnabled)
        return;
    const StudioView &v = m_session->view();
    // Local tempo change -> broadcast to Link peers.
    if (std::fabs(v.bpm - m_lastStudioBpm) > 0.05) {
        m_lastStudioBpm = v.bpm;
        m_link->setTempo(v.bpm);
    }
    // Local pause/play change -> broadcast when Start/Stop Sync is enabled.
    const bool paused = m_session->paused();
    if (paused != m_lastStudioPaused) {
        m_lastStudioPaused = paused;
        if (m_settings.linkStartStopSync)
            m_link->setPlaying(!paused);
    }
    const auto st = m_link->state();
    if (st.peers > 0 || st.tempoSeq != m_lastLinkTempoSeq) {
        const bool snap = st.tempoSeq != m_lastLinkTempoSeq;
        m_lastLinkTempoSeq = st.tempoSeq;
        StudioMsg msg;
        msg.kind = StudioMsg::LinkSync;
        msg.d0 = st.bpm;
        msg.d1 = st.phase;
        msg.value = snap ? 1 : 0;
        m_studio->post(msg);
        m_lastStudioBpm = st.bpm;
    }
    if (m_settings.linkStartStopSync && st.startStopSeq != m_lastLinkStartStopSeq) {
        m_lastLinkStartStopSeq = st.startStopSeq;
        if (st.isPlaying && m_session->paused())
            m_session->togglePause();
        else if (!st.isPlaying && !m_session->paused())
            m_session->togglePause();
        m_lastStudioPaused = m_session->paused();
    }
}

void Backend::applyMidiSettings() {
    if (!m_midi || m_simulated)
        return;
    // MIDI Out
    if (m_settings.midiOutEnabled) {
        m_midi->openOutput(m_settings.midiOutPort.toStdString());
        {
            std::lock_guard lock(m_midiLock);
            m_midiRouter->setMpe(m_settings.midiOutMpe);
            m_midiRouter->sendSetup();
        }
        m_studio->setMidiTap(m_midi->outputOpen());
    } else {
        m_studio->setMidiTap(false);
        {
            std::lock_guard lock(m_midiLock);
            m_midiRouter->allNotesOff();
        }
        m_midi->closeOutput();
    }
    // MIDI In
    if (m_settings.midiInEnabled) {
        m_midi->openInput(m_settings.midiInPort.toStdString(),
                          [this](const MidiMessage &msg) { m_session->midiInput(msg); });
    } else {
        m_midi->closeInput();
        m_session->clearMidiNotes();
    }
}

QVariantList Backend::midiOutputs() const {
    return m_midi ? toDeviceList(m_midi->listOutputs()) : QVariantList{};
}

QVariantList Backend::midiInputs() const {
    return m_midi ? toDeviceList(m_midi->listInputs()) : QVariantList{};
}

void Backend::setMidiOutEnabled(bool on) {
    m_settings.midiOutEnabled = on;
    applyMidiSettings();
    saveSettings();
    m_session->say(on ? (m_settings.midiOutMpe ? tr("MIDI Out on (MPE)") : tr("MIDI Out on")) : tr("MIDI Out off"));
    emit settingsChanged();
}

void Backend::setMidiOutPort(const QString &portId) {
    m_settings.midiOutPort = portId;
    if (m_settings.midiOutEnabled)
        applyMidiSettings();
    saveSettings();
    emit settingsChanged();
}

void Backend::setMidiOutMpe(bool on) {
    m_settings.midiOutMpe = on;
    {
        std::lock_guard lock(m_midiLock);
        if (m_midiRouter)
            m_midiRouter->setMpe(on);
    }
    saveSettings();
    emit settingsChanged();
}

void Backend::setMidiInEnabled(bool on) {
    m_settings.midiInEnabled = on;
    applyMidiSettings();
    saveSettings();
    m_session->say(on ? tr("MIDI In on") : tr("MIDI In off"));
    emit settingsChanged();
}

void Backend::setMidiInPort(const QString &portId) {
    m_settings.midiInPort = portId;
    if (m_settings.midiInEnabled)
        applyMidiSettings();
    saveSettings();
    emit settingsChanged();
}

void Backend::refreshDevices() {
    if (m_touch && !m_simulated)
        m_touch->rescan();
    emit settingsChanged();
    emit changed();
}

QVariantMap Backend::rotationState() const {
    if (!m_rotationsOpen)
        return {};
    const auto &editor = *m_rotations;
    auto state = editor.state();
    state["overdub"] = m_rotationOverdub;
    state["countdown"] = m_rotationCountdown;
    state["taking"] = m_rotationTake >= 0;
    state["ownTake"] = m_rotationTake >= 0 && m_rotationTake == m_rotations->armedSlot;
    state["waiting"] = m_rotationTake >= 0 && m_session->view().parts[0].takeBeats == 0;
    state["takeLength"] = m_rotations->takeLength;
    state["period"] = m_rotations->expected.length;
    state["preview"] = m_rotations->preview;
    state["held"] = m_rotations->pattern.heldSub() && m_rotations->pad == drums::Sub;
    const auto &lanes = m_rotations->pattern.lanes;
    const bool solo = std::any_of(std::begin(lanes), std::end(lanes), [](const auto &l) { return l.solo; });
    const auto &part = m_session->view().parts[0];
    state["playing"] = part.playing >= 0 && part.playing == editor.slot;
    const auto &recent = m_studio->recentDrums();
    QVariantList recentHits;
    QVariantList recentByLane[drums::PadCount];
    if (part.recording < 0 && !part.overdub && recent.subscription == m_rotationSubscription &&
        recent.revision >= editor.nextCaptureRevision) {
        const double anchor = editor.expected.length > 0 ? recent.anchors[editor.slot] : 0;
        for (size_t i = recent.count; i > 0; --i) {
            const auto &hit = recent.hits[i - 1];
            if (!editor.rememberable(hit))
                continue;
            const int pad = hit.c.i[0];
            const double phase = lanes[pad].time(editor.remembered(hit, anchor)) / lanes[pad].length;
            recentHits << QVariantMap{{"pad", pad}, {"phase", phase}};
            recentByLane[pad] << QVariantMap{{"phase", phase}};
        }
    }
    state["recentHits"] = recentHits;
    QVariantList rings;
    for (int i = 0; i < drums::PadCount; ++i) {
        const auto &lane = lanes[i];
        if (lane.hits.empty() && recentByLane[i].empty())
            continue;
        QVariantList hits;
        for (const auto &hit : lane.hits)
            hits << QVariantMap{{"phase", lane.time(hit) / lane.length}, {"ghost", hit.ghost}};
        rings << QVariantMap{{"pad", i}, {"length", lane.length}, {"hits", hits},
                             {"recentHits", recentByLane[i]}, {"silent", lane.mute || !lane.level || (solo && !lane.solo)}};
    }
    state["lanes"] = rings;
    return state;
}

double Backend::rotationBeat() const {
    if (!m_rotationsOpen)
        return -1;
    const auto &recent = m_studio->recentDrums();
    const double anchor = m_rotations->expected.length > 0
        ? (recent.subscription == m_rotationSubscription ? recent.anchors[m_rotations->slot] : m_rotations->expected.anchor)
        : 0;
    return std::max(0.0, m_session->view().beat - anchor);
}

void Backend::showRotations(bool open) {
    if (open && page() == 0) {
        if (!m_rotations || m_rotations->starts != m_session->rotationGeneration()) {
            m_rotations = std::make_unique<RotationEditor>();
            m_rotations->starts = m_session->rotationGeneration();
        }
        const int kit = soundIndex();
        if (kit < 0 || kit >= drums::KitCount || (kit >= drums::Hang && kit <= drums::Cuica)) {
            m_session->say(tr("Rotations needs a 16-pad drum kit."));
            open = false;
        } else if (!m_rotations->open(*m_studio, m_session->view().parts[0], m_session.get())) {
            m_session->say(tr("Studio busy. Try opening Rotations again."));
            open = false;
        } else {
            m_rotations->kit = kit;
        }
    }
    open = open && page() == 0;
    if (open != m_rotationsOpen)
        m_studio->watchRecentDrums(open ? ++m_rotationSubscription : 0);
    m_rotationsOpen = open;
    emit rotationsChanged();
}

void Backend::trackRotations() {
    auto &editor = *m_rotations;
    const auto &part = m_session->view().parts[0];
    if (page() != 0 || tutorialActive() || editor.starts != m_session->rotationGeneration()) {
        showRotations(false);
        return;
    }
    m_studio->fetchRecentDrums();
    const auto &recent = m_studio->recentDrums();
    const double anchor = recent.anchors[editor.slot];
    const bool recentChanged = recent.subscription != m_lastRotationSubscription || recent.head != editor.recentHead ||
                               recent.count != editor.recentCount || recent.revision != editor.recentRevision ||
                               anchor != editor.recentAnchor;
    editor.recentHead = recent.head;
    editor.recentCount = recent.count;
    m_lastRotationSubscription = recent.subscription;
    editor.recentRevision = recent.revision;
    editor.recentAnchor = anchor;
    const bool playing = part.playing >= 0 && part.playing == editor.slot;
    const int countdown = part.recording >= 0 ? int(std::ceil(part.takeAt - m_session->view().beat)) : 0;
    const bool finished = m_rotationOverdub && !part.overdub;
    const bool changed = m_rotationOverdub != part.overdub || m_rotationCountdown != countdown ||
                         m_rotationTake != part.recording || m_rotationPlaying != playing || recentChanged;
    m_rotationPlaying = playing;
    if (part.recording < 0 && m_rotationTake >= 0)
        editor.armedSlot = -1;
    m_rotationTake = part.recording;
    m_rotationCountdown = countdown;
    m_rotationOverdub = part.overdub;
    // Reading the studio snapshot copies all clips. Bound the refresh
    // rate during rolls and always read once more at the end of a pass.
    const double now = monotonicSeconds();
    const bool added = part.overdub && now >= editor.nextRefresh && part.playing == editor.slot &&
                       part.clips[editor.slot].events != int(editor.expected.events.size());
    if (added)
        editor.nextRefresh = now + 0.1;
    if (added || finished || editor.takes != part.takes || editor.kit != soundIndex() ||
        (part.playing >= 0 && part.playing != editor.slot)) {
        const bool extended = part.playing == editor.slot && part.clips[editor.slot].events > int(editor.expected.events.size());
        showRotations(true);
        if (m_rotationsOpen && !editor.preview && !part.overdub && (finished || extended))
            m_session->setDrumRotations(editor.slot, editor.expected, rotationData(editor.pattern));
        return;
    }
    // Only a live strike selects a lane. Loop playback lights the pads too.
    int selected = editor.pad;
    for (int i = 0; i < drums::PadCount; ++i) {
        const float strength = part.data[drums::kDataHeard + i];
        if (strength > editor.heard[i] + 0.01f)
            selected = i;
        editor.heard[i] = strength;
    }
    if (changed || selected != editor.pad) {
        editor.pad = selected;
        emit rotationsChanged();
    }
}

void Backend::editRotation(const QString &action, int value, double amount) {
    if (!m_rotationsOpen || page() != 0)
        return;
    auto &editor = *m_rotations;
    const auto &part = m_session->view().parts[0];
    if (action == "pad" && value >= 0 && value < drums::PadCount) {
        editor.pad = value;
        emit rotationsChanged();
        return;
    }
    if (action == "overdub" && (part.overdub || (!editor.preview && part.recording < 0 && part.queued < 0))) {
        if (!part.overdub && (part.playing != editor.slot || m_session->paused())) {
            m_session->say(tr("Play a drum loop first."));
            return;
        }
        sendKey(Qt::Key_F10, 0, true, false, {});
        sendKey(Qt::Key_F10, 0, false, false, {});
        return;
    }
    if (action == "cancel" && part.recording >= 0 && part.recording == editor.armedSlot) {
        StudioMsg cancel;
        cancel.kind = StudioMsg::CancelRecord;
        cancel.part = 0;
        if (!m_studio->post(cancel))
            m_session->say(tr("Drum transport busy. Try again."));
        return;
    }
    const bool capture = action == "capture";
    if (capture && (editor.preview || part.overdub))
        return;
    if (part.recording >= 0 || part.overdub || part.queued >= 0) {
        m_session->say(tr("Finish recording or switching loops before editing."));
        return;
    }
    if (action == "pass" || action == "first") {
        if (value < 1 || value > 64 || (value > 2 && value % kBeatsPerBar))
            return;
        if (m_session->paused()) {
            m_session->say(tr("Resume playback before recording."));
            return;
        }
        int slot = 0;
        while (slot < kClipSlots && part.clips[slot].lengthBeats > 0)
            ++slot;
        if (slot == kClipSlots) {
            m_session->say(tr("No empty drum slot. Free one before recording."));
            return;
        }
        StudioMsg take;
        take.kind = action == "first" ? StudioMsg::TakeOnHit : StudioMsg::TakeBars;
        if (action == "first")
            take.value = value;
        take.part = 0;
        take.slot = slot;
        take.d0 = std::ceil((m_session->view().beat + 1) / kBeatsPerBar) * kBeatsPerBar;
        take.d1 = take.d0 + value;
        if (m_studio->post(take)) {
            editor.armedSlot = slot;
            editor.takeLength = value;
        } else
            m_session->say(tr("Drum transport busy. Try again."));
        return;
    }
    const auto &recent = m_studio->recentDrums();
    RotationClip next = editor.pattern;
    bool hasRecent = false;
    if (capture && recent.subscription == m_rotationSubscription &&
        recent.revision >= editor.nextCaptureRevision) {
        const double anchor = editor.expected.length > 0 ? recent.anchors[editor.slot] : 0;
        for (size_t i = recent.count; i > 0; --i) {
            const auto &hit = recent.hits[i - 1];
            if (editor.rememberable(hit)) {
                next.lanes[hit.c.i[0]].hits.push_back(editor.remembered(hit, anchor));
                hasRecent = true;
            }
        }
    }
    if (action == "play" || (capture && !hasRecent)) {
        if (editor.expected.events.empty()) {
            m_session->say(capture ? tr("Play a pad first.") : tr("Click the ring to add a hit first."));
            return;
        }
        if (capture && part.playing == editor.slot)
            return;
        StudioMsg m;
        m.kind = part.playing == editor.slot ? StudioMsg::Stop : StudioMsg::Launch;
        m.part = 0;
        m.slot = editor.slot;
        m.value = 2; // Join the loop at its current clock phase.
        if (!m_studio->post(m))
            m_session->say(tr("Drum transport busy. Try again."));
        return;
    }

    if (editor.preview || (editor.pad == drums::Sub && editor.pattern.heldSub() &&
                           action != "undo" && action != "redo" && !capture)) {
        m_session->say(tr("Playback only. Choose another drum or start a new pass."));
        return;
    }
    if (action == "undo" || action == "redo") {
        auto &history = action == "undo" ? editor.undo : editor.redo;
        if (history.empty())
            return;
        next = history.back();
    } else if (!capture && !editor.change(next, part, action, value, amount)) {
        m_session->say(tr("Choose a grid that fits this length in 1–96 steps."));
        return;
    }
    ClipSet::Clip clip;
    if (!next.compile(clip)) {
        m_session->say(tr("These rotations exceed 256 beats or 2048 hits. Shorten a lane first."));
        return;
    }
    if (capture || !Studio::sameClip(clip, editor.expected)) {
        if (action == "undo" || action == "redo") {
            // Mirror the session history for audible edits. A settings-only
            // change above never advances the studio's undo stack.
            if (action == "undo")
                m_session->undoTake();
            else
                m_session->redoTake();
            ClipSet result;
            if (!m_studio->readClips(result)) {
                showRotations(true);
                return;
            }
            auto &actual = result.clips[0][editor.slot];
            // A reopened clip has rounded positions. The history still
            // contains the original phases, so compare at song precision.
            if (!Studio::sameClip(actual, clip) &&
                (actual.length <= 0 || clip.length <= 0 || clipToJson(0, actual) != clipToJson(0, clip))) {
                showRotations(true);
                return;
            }
            clip = std::move(actual);
        } else {
            const bool launch = capture || (editor.expected.events.empty() && !clip.events.empty() && !loopsPaused());
            auto expected = editor.expected;
            if (recent.subscription == m_rotationSubscription)
                expected.anchor = recent.anchors[editor.slot];
            clip.anchor = expected.length > 0 ? expected.anchor : 0;
            if (!m_studio->editClip(0, editor.slot, expected, clip, launch, true, capture ? &recent : nullptr)) {
                m_session->say(tr("Loop changed or busy. Edit skipped."));
                showRotations(true);
                return;
            }
            if (!Studio::sameClip(clip, editor.expected))
                ++editor.takes;
            if (capture)
                editor.nextCaptureRevision = recent.revision + 1;
        }
    }
    auto &dest = action == "undo" ? editor.redo : editor.undo;
    if (dest.size() == kUndoSteps)
        dest.erase(dest.begin());
    dest.push_back(std::move(editor.pattern));
    if (action == "undo")
        editor.undo.pop_back();
    else if (action == "redo")
        editor.redo.pop_back();
    else
        editor.redo.clear();
    editor.pattern = std::move(next);
    editor.expected = std::move(clip);
    m_session->setDrumRotations(editor.slot, editor.expected, rotationData(editor.pattern));
    emit rotationsChanged();
}
