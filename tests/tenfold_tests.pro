QT += core gui gui-private testlib
CONFIG += c++20 console testcase release link_pkgconfig
TARGET = tenfold_tests
TEMPLATE = app
# A plain binary on macOS too, not an app bundle.
CONFIG -= app_bundle

QMAKE_CXXFLAGS_RELEASE -= -O2
QMAKE_CXXFLAGS_RELEASE += -O3 -ffast-math -fno-finite-math-only

INCLUDEPATH += ../src
# The visualizer's tests read its shaders and their baked .qsb from the source.
DEFINES += TENFOLD_SRC=\\\"$$PWD/../src\\\"
DEPENDPATH += ../src

# Everything but the window: the studio, the session, every part, the
# offline player.
HEADERS += testkit.h \
    ../src/console.h ../src/contacts.h ../src/dsp.h ../src/electro.h ../src/feltpiano.h ../src/fm.h ../src/fx.h ../src/gong.h ../src/trombamarina.h ../src/daxophone.h ../src/guitar.h ../src/cleanguitar.h ../src/nylonguitar.h ../src/acoustic.h ../src/saxophone.h ../src/cello.h ../src/violin.h ../src/brass.h ../src/drive.h ../src/mallets.h ../src/harmonica.h ../src/clarinet.h ../src/aeolian.h ../src/chladni.h ../src/wurlitzer.h ../src/clavinet.h ../src/plucked.h ../src/marxophone.h ../src/oud.h ../src/kora.h ../src/koto.h ../src/helix.h ../src/pulsar.h ../src/choir.h ../src/hang.h ../src/marimbula.h ../src/pbass.h ../src/tabla.h ../src/udu.h ../src/slitdrum.h ../src/pipedrum.h ../src/khishba.h ../src/cuica.h ../src/livedrums.h ../src/orchestral.h ../src/urbankits.h ../src/export.h ../src/link.h ../src/midi.h ../src/offline.h ../src/part.h \
    ../src/parts.h ../src/phrase.h ../src/session.h ../src/settings.h ../src/songfile.h ../src/studio.h ../src/touch.h \
    ../src/platform.h ../src/tuning.h ../src/tutorial.h ../src/vocal.h ../src/sampler.h ../src/sampleanalysis.h ../src/visual.h ../src/recorder.h ../src/scream.h ../src/wav.h

PARTS = ../src/drums.cpp ../src/bass.cpp ../src/chords.cpp ../src/lead.cpp ../src/arp.cpp \
        ../src/atmos.cpp ../src/risers.cpp ../src/vocal.cpp ../src/sampler.cpp ../src/arrange.cpp

SOURCES += main.cpp framework_tests.cpp connectivity_tests.cpp \
    drums_tests.cpp livedrums_tests.cpp orchestral_tests.cpp urbankits_tests.cpp hang_tests.cpp tabla_tests.cpp udu_tests.cpp khishba_tests.cpp slitdrum_tests.cpp pipedrum_tests.cpp cuica_tests.cpp scream_tests.cpp gong_tests.cpp trombamarina_tests.cpp daxophone_tests.cpp guitar_tests.cpp cleanguitar_tests.cpp nylonguitar_tests.cpp acoustic_tests.cpp saxophone_tests.cpp cello_tests.cpp violin_tests.cpp brass_tests.cpp drive_tests.cpp mallets_tests.cpp harmonica_tests.cpp clarinet_tests.cpp aeolian_tests.cpp chladni_tests.cpp wurliclav_tests.cpp marxophone_tests.cpp oud_tests.cpp kora_tests.cpp koto_tests.cpp helix_tests.cpp pulsar_tests.cpp choir_tests.cpp feltpiano_tests.cpp bass_tests.cpp fm_tests.cpp marimbula_tests.cpp pbass_tests.cpp chords_tests.cpp lead_tests.cpp arp_tests.cpp \
    atmos_tests.cpp risers_tests.cpp vocal_tests.cpp sampler_tests.cpp arrange_tests.cpp tutorial_tests.cpp song_tests.cpp export_tests.cpp visual_tests.cpp newcomer_tests.cpp \
    ../src/console.cpp ../src/contacts.cpp ../src/export.cpp ../src/link.cpp ../src/midi.cpp ../src/offline.cpp ../src/parts.cpp ../src/session.cpp ../src/settings.cpp ../src/songfile.cpp ../src/studio.cpp \
    ../src/tuning.cpp ../src/tutorial.cpp ../src/visual.cpp ../src/recorder.cpp \
    $$PARTS
# Kargyraa, the vocal page's Tuvan growl.
HEADERS += ../src/kargyraa.h ../src/howl.h ../src/outputkind.h ../src/beautify.h
SOURCES += kargyraa_tests.cpp
# The stem separator and the restorer (each network itself is checked when
# its weights are there).
HEADERS += ../src/stems.h ../src/restore.h
SOURCES += stems_tests.cpp ../src/stems.cpp restore_tests.cpp ../src/restore.cpp

# The typeface the pages lay out their buttons with, as in the app.
RESOURCES += ../src/fonts.qrc

# The one piece of the platform the tests touch: how the Linux trackpad
# says what it's missing.
linux {
    INCLUDEPATH += ../src/linux
    HEADERS += ../src/linux/touchpads.h ../src/linux/touchsource.h
    SOURCES += ../src/linux/touchpads.cpp ../src/linux/touchsource.cpp
}

win32-g++ {
    RC_FILE = ../src/windows/tenfold.rc
    RC_INCLUDEPATH += $$PWD/../src/windows
    DEFINES += _WIN32_WINNT=0x0A00 NOMINMAX
    LIBS += -lws2_32
    QMAKE_LFLAGS += -Wl,--stack,16777216
}
