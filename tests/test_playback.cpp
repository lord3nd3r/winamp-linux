#include <QtTest>
#include <QObject>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QScopedValueRollback>
#include <QTemporaryDir>
#include <QUrl>
#include <memory>

#include <QMenu>
#include <QAction>
#include "../src/constants.h"
#include "../src/winamp_window.h"
#include "../src/video.h"
#include "../src/global_hotkeys.h"

bool g_isModernSkin = false;
ModernSkinEngine *g_modernSkin = nullptr;
SkinPlaylistColors g_plColors;
bool g_snapWindowsEnabled = true;
int g_snapDistance = 25;
QColor visColors[24];

#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
void Mpris2PlayerAdaptor::Next() {
    WinampWindow *w = qobject_cast<WinampWindow *>(parent());
    if (w && w->getPlaylistWindow())
        w->playNext();
}
void Mpris2PlayerAdaptor::Previous() {
    WinampWindow *w = qobject_cast<WinampWindow *>(parent());
    if (w && w->getPlaylistWindow())
        w->playPrevious();
}
double Mpris2PlayerAdaptor::volume() const {
    WinampWindow *w = qobject_cast<WinampWindow *>(parent());
    if (w)
        return w->getPluginVolume() / 255.0;
    return m_audioOutput ? m_audioOutput->volume() : 0.0;
}
void Mpris2PlayerAdaptor::setVolume(double v) {
    const double clamped = qBound(0.0, v, 1.0);
    WinampWindow *w = qobject_cast<WinampWindow *>(parent());
    if (w) {
        w->setPluginVolume(qRound(clamped * 255.0));
        return;
    }
    if (m_audioOutput)
        m_audioOutput->setVolume(clamped);
}
void Mpris2PlayerAdaptor::OpenUri(const QString &uri) {
    WinampWindow *w = qobject_cast<WinampWindow *>(parent());
    if (!w || uri.isEmpty())
        return;
    const QUrl url = QUrl::fromUserInput(uri.trimmed());
    if (url.isLocalFile()) {
        w->playTrack(url.toLocalFile());
        return;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme == QLatin1String("http") || scheme == QLatin1String("https"))
        w->playUrl(url.toString());
}
#endif

class TestPlayback : public QObject {
    Q_OBJECT

private slots:
    void testModernLayout() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QPixmap image(12, 10);
        image.fill(Qt::red);
        QVERIFY(image.save(dir.filePath("buttons.png")));
        QFile root(dir.filePath("SKIN.XML"));
        QVERIFY(root.open(QFile::WriteOnly));
        root.write(R"(<WinampAbstractionLayer><include file="parts.xml"/></WinampAbstractionLayer>)");
        root.close();
        QFile parts(dir.filePath("parts.xml"));
        QVERIFY(parts.open(QFile::WriteOnly));
        parts.write(R"(<elements><bitmap id="custom" file="buttons.png"/></elements>
            <Wasabi:StandardFrame:NoStatus/>
            <container id="main">
              <groupdef id="transport">
                <button action="PLAY" image="CUSTOM" x="3" y="5"/>
                <togglebutton id="Shuffle" image="custom" x="23" y="5"/>
                <slider action="VOLUME" x="1" y="20" w="100" h="12" thumb="custom"/>
              </groupdef>
              <groupdef id="LeftDrawer"><slider action="EQ_BAND" param="1" w="10" h="20"/></groupdef>
              <groupdef id="RightDrawer"><component param="guid:pl" w="36" h="42"/></groupdef>
              <layout id="normal" w="180" h="60">
                <group id="transport" x="20" y="10"/>
                <group id="LeftDrawer" x="8" y="30"/>
                <group id="RightDrawer" x="140" y="5"/>
                <component param="guid:avs" x="75" y="1" w="40" h="24"/>
                <button id="avsToggle" image="custom" x="124" y="5"/>
              </layout>
            </container>)");
        parts.close();
        QVERIFY(isModernSkinDir(dir.path()));
        WinampWindow w;
        QSettings saved(dir.filePath("startup.ini"), QSettings::IniFormat);
        saved.setValue("WindowState/alwaysOnTop", true);
        saved.setValue("Playback/eqVisible", true);
        saved.setValue("Playback/plVisible", true);
        w.readSettings(saved);
        QVERIFY(w.isHidden());
        QVERIFY(w.eqWindow->isHidden());
        QVERIFY(w.playlistWindow->isHidden());
        QVERIFY(w.modernSkin.loadSkin(dir.path()));
        w.isModernSkin = true;
        w.refreshModernLayout();
        w.showPlayer();
        QVERIFY(w.isVisible());
        QVERIFY(w.eqBtnOn && w.plBtnOn);
        QVERIFY(w.eqWindow->isHidden());
        QVERIFY(w.playlistWindow->isHidden());
        QTest::keyClick(&w, Qt::Key_E, Qt::AltModifier);
        QCOMPARE(w.modernHit({145, 15}), -1);
        QVERIFY(w.playlistWindow->isHidden());
        QTest::keyClick(&w, Qt::Key_E, Qt::AltModifier);
        QVERIFY(w.modernHit({145, 15}) >= 0);
        QTest::keyClick(&w, Qt::Key_G, Qt::AltModifier);
        QVERIFY(!w.modernSkin.layout.leftOpen);
        QVERIFY(w.eqWindow->isHidden());
        QCOMPARE(w.size(), QSize(180, 60));
        QVERIFY(w.modernSkin.layout.hasAvs);
        QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(128, 8));
        QVERIFY(w.inlineAvs.enabled());
        QVERIFY(!w.milkdropWindow);
        QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(128, 8));
        QVERIFY(!w.inlineAvs.enabled());
        QCOMPARE(w.modernHit({23, 15}), 0);
        QCOMPARE(w.modernHit({3, 5}), -1);
        QCOMPARE(w.grab().toImage().pixelColor(25, 18), QColor(Qt::red));
        const bool initial = w.shuffleOn;
        QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(45, 19));
        QCOMPARE(w.shuffleOn, !initial);
        QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(120, 36));
        QCOMPARE(w.getPluginVolume(), 255);
        QVERIFY(!w.modernSkin.selectLayout("missing"));
        QCOMPARE(w.modernHit({23, 15}), 0);
        QVERIFY(parts.open(QFile::WriteOnly | QFile::Truncate));
        parts.write(R"(<elements><bitmap id="custom" file="buttons.png"/></elements>)");
        parts.close();
        w.isModernSkin = false;
        w.modernSkin = ModernSkinEngine();
        w.syncStandalonePanels();
        QVERIFY(w.eqWindow->isVisible());
        QVERIFY(w.playlistWindow->isVisible());
        ModernSkinEngine incomplete;
        QVERIFY(!incomplete.loadSkin(dir.path()));

        QVERIFY(parts.open(QFile::WriteOnly | QFile::Truncate));
        parts.write(R"(<elements><bitmap id="p" file="buttons.png"/></elements>
            <container id="main"><layout id="normal" w="180" h="60">
            <include file="controls.xml"/></layout></container>)");
        parts.close();
        QFile controls(dir.filePath("controls.xml"));
        QVERIFY(controls.open(QIODevice::WriteOnly));
        controls.write(R"(<button action="PLAY" image="p" x="3" y="5"/>
            <component param="guid:pl" x="30" y="5" w="60" h="42"/>)");
        controls.close();
        QVERIFY(w.modernSkin.loadSkin(dir.path()));
        w.isModernSkin = true;
        w.refreshModernLayout();
        QVERIFY(w.modernHit({35, 10}) >= 0);
        w.togglePanel(false);
        QCOMPARE(w.modernHit({35, 10}), -1);
        QVERIFY(w.playlistWindow->isHidden());
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    void testUnusedPlayerCleanup() {
        // An idle second player can be released without ever loading a URL.
        auto *unused = new QMediaPlayer;
        waReleaseMediaPlayer(unused);
        delete unused;
        QVERIFY(!waSourceGate().requests.contains(unused));
        QVERIFY(!waSourceGate().hooked.contains(unused));
    }

    void testInlineAvsAudio() {
        if (!QFileInfo(QCoreApplication::applicationDirPath() + "/avs/winamp-avs").isExecutable())
            QSKIP("Optional AVS helper is not installed");
        QWidget parent;
        InlineAvs avs(&parent);
        avs.setEnabled(true);
        QAudioFormat format;
        format.setSampleRate(44100);
        format.setChannelCount(1);
        format.setSampleFormat(QAudioFormat::Int16);
        QAudioBuffer tone(1024, format);
        auto *pcm = tone.data<qint16>();
        for (int i = 0; i < tone.frameCount(); ++i)
            pcm[i] = qint16(20000 * std::sin(i * 0.05));
        QTimer timer;
        connect(&timer, &QTimer::timeout, &parent, [&]() { avs.feed(tone); });
        timer.start(32);
        QTRY_VERIFY_WITH_TIMEOUT(!avs.frame().isNull(), 3000);
        QCOMPARE(avs.frame().size(), QSize(Avs::width, Avs::height));
        const QImage first = avs.frame().copy();
        QTRY_VERIFY_WITH_TIMEOUT(avs.frame() != first && !avs.frame().isNull(), 3000);
        avs.nextPreset();
        QVERIFY(avs.frame().isNull());
        QTRY_VERIFY_WITH_TIMEOUT(!avs.frame().isNull(), 3000);
        avs.setEnabled(false);
        QVERIFY(avs.frame().isNull());
    }
#endif

    void testEqClassicControls() {
        WinampWindow w;
        auto &sheet = WinampBitmaps::instance().eqmain;
        QScopedValueRollback<QPixmap> restore(sheet, QPixmap(275, 315));
        sheet.fill(Qt::black);
        QPainter painter(&sheet);
        painter.fillRect(0, 164, 11, 11, Qt::yellow);
        painter.end();
        w.eqBtnOn = true;
        w.eqWindow->show();
        for (int y : {43, 95}) {
            QTest::mouseClick(w.eqWindow, Qt::LeftButton, Qt::NoModifier, QPoint(84, y));
            QCOMPARE(w.eqWindow->getBandValue(0), y == 43 ? 63 : 0);
            QCOMPARE(w.eqWindow->grab().toImage().pixelColor(84, y), QColor(Qt::yellow));
        }
        QTest::mouseClick(w.eqWindow, Qt::LeftButton, Qt::NoModifier, QPoint(268, 7));
        QVERIFY(!w.eqBtnOn);
        QVERIFY(w.eqWindow->isHidden());
    }

    void testEqButtonStates() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QPixmap icon(12, 10);
        icon.fill(Qt::red);
        QVERIFY(icon.save(dir.filePath("off.png")));
        icon.fill(Qt::green);
        QVERIFY(icon.save(dir.filePath("on.png")));
        QFile root(dir.filePath("skin.xml"));
        QVERIFY(root.open(QFile::WriteOnly));
        root.write(R"(<WinampAbstractionLayer>
            <elements><bitmap id="eq.off" file="off.png"/><bitmap id="eq.on" file="on.png"/></elements>
            <container id="main">
              <groupdef id="player">
                <button action="PLAY" image="eq.off"/>
                <button id="eqToggle" action="SWITCH" param="normal" image="eq.off" x="20"/>
              </groupdef>
              <layout id="normal" w="120" h="60">
                <group id="player" w="120" h="20"/>
                <button action="EQ_TOGGLE" image="eq.off" activeImage="eq.on" x="20" y="30"/>
                <button action="EQ_AUTO" image="eq.off" activeImage="eq.on" x="40" y="30"/>
                <button id="eqclose" action="SWITCH" param="closed" image="eq.off" x="60" y="30"/>
                <slider action="EQ_BAND" param="1" x="90" w="10" h="20"/>
              </layout>
              <layout id="closed" w="120" h="20"><group id="player" w="120" h="20"/></layout>
            </container></WinampAbstractionLayer>)");
        root.close();
        WinampWindow w;
        QVERIFY(w.modernSkin.loadSkin(dir.path()));
        w.isModernSkin = true;
        w.eqBtnOn = false;
        w.refreshModernLayout();
        w.showPlayer();
        auto click = [&](QPoint p) { QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, p); };
        auto color = [&](QPoint p) { return w.grab().toImage().pixelColor(p); };
        const QPoint panel(25, 5), power(25, 35), automatic(45, 35);
        QCOMPARE(color(panel), QColor(Qt::green));
        click(panel);
        QCOMPARE(w.height(), 20);
        QCOMPARE(color(panel), QColor(Qt::red));
        click(panel);
        QCOMPARE(w.height(), 60);
        QCOMPARE(color(panel), QColor(Qt::green));
        const bool initiallyOn = w.eqWindow->isEnabled();
        const bool wasAuto = w.eqWindow->isAutoEnabled();
        click(automatic);
        QCOMPARE(color(automatic), QColor(wasAuto ? Qt::red : Qt::green));
        QCOMPARE(w.eqWindow->isEnabled(), initiallyOn);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        w.balance = 0;
        w.setPluginVolume(0);
        w.eqWindow->setSliderValue(1, 63);
        for (bool on : {!initiallyOn, initiallyOn}) {
            click(power);
            QCOMPARE(color(power), QColor(on ? Qt::green : Qt::red));
            QCOMPARE(w.eqWindow->getBandGainDb(0), on ? 12.f : 0.f);
            QCOMPARE(color(panel), QColor(Qt::green));
            if (!QMediaDevices::defaultAudioOutput().isNull()) {
                QAudioFormat fmt;
                fmt.setSampleRate(48000);
                fmt.setChannelCount(2);
                fmt.setSampleFormat(QAudioFormat::Float);
                QAudioBuffer block(512, fmt);
                std::fill_n(block.data<float>(), block.sampleCount(), 0.f);
                w.processAudioBuffer(block);
                QCOMPARE(w.eqDspActive, on);
            }
        }
#else
        QCOMPARE(color(power), QColor(Qt::red));
#endif
    }

    void testClassicMeterReset() {
        WinampWindow w;
        w.vuData[0] = w.vuData[1] = 0.8f;
        w.oscData[1] = 0.5f;
        w.spectrumData[3] = 1.f;
        w.saBarHeight[3] = w.saPeakHeight[3] = 15;
        w.saBarFalloffAccum[3] = w.saPeakVel[3] = 0.5f;
        w.nextPlayer->playbackStateChanged(QMediaPlayer::StoppedState);
        QCOMPARE(w.vuData[0], 0.8f);
        w.player->playbackStateChanged(QMediaPlayer::StoppedState);
        QCOMPARE(w.vuData[0], 0.f);
        QCOMPARE(w.vuData[1], 0.f);
        QCOMPARE(w.oscData[1], 0.f);
        QCOMPARE(w.spectrumData[3], 0.f);
        QCOMPARE(w.saBarHeight[3], 0);
        QCOMPARE(w.saPeakHeight[3], 0);
        QCOMPARE(w.saBarFalloffAccum[3], 0.f);
        QCOMPARE(w.saPeakVel[3], 0.f);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QAudioFormat format;
        format.setSampleRate(44100);
        format.setChannelCount(1);
        format.setSampleFormat(QAudioFormat::Float);
        QAudioBuffer late(512, format);
        std::fill_n(late.data<float>(), 512, 0.5f);
        if (w.eqWindow->isEnabled()) w.eqWindow->tryToggleEnabled();
        w.balance = 0;
        w.processAudioBuffer(late);
        QCOMPARE(w.vuData[0], 0.f);
        QCOMPARE(w.oscData[1], 0.f);
#endif
    }

    void testEditedSuccessor();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    void testCueTransitions();
    void testAbandonedFade();
#endif
    void testTerminalSpectrum();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    void testSurroundSinkReuse();
    void testIntegerMeterScaling();
#endif
    void testGaplessSwapFollowsActivePlayer();
    void testGaplessClearsStaleSuccessor();
    void testSettingsWrite();
    void testStalePlaybackCallback();
    void testLocalPlaylistEnqueuesEveryEntry();
    void testPreviousMatchesNextWrap();
    void testRepeatCyclesOffAllOne();
    void testMprisVolumeAndOpenUri();
    void testCrossfadeOffStillGapless();
    void testCrossfadeWouldStart();
    void testManualNextSkipsCrossfade();
    void testEasyMoveAndCrossfadeSettings();
    void testCueTrackBounds();
    void testVideoWindowMenuState();
    void testVideoFrameSpritesAndFallback();
    void testVideoStaysAttachedWhenAlwaysOnTop();
};

static void writeSilence(const QString &path, int seconds) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    // Mono, 8 kHz, 16-bit PCM silence.
    QDataStream out(&f);
    out.setByteOrder(QDataStream::LittleEndian);
    out.writeRawData("RIFF", 4);
    out << quint32(36 + seconds * 16000);
    out.writeRawData("WAVEfmt ", 8);
    out << quint32(16) << quint16(1) << quint16(1) << quint32(8000)
        << quint32(16000) << quint16(2) << quint16(16);
    out.writeRawData("data", 4);
    out << quint32(seconds * 16000);
    f.write(QByteArray(seconds * 16000, 0));
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
void TestPlayback::testCueTransitions() {
    if (QMediaDevices::defaultAudioOutput().isNull())
        QSKIP("Requires an audio output device");
    QTemporaryDir dir;
    const auto song = dir.filePath("album.wav");
    const auto other = dir.filePath("other.wav");
    writeSilence(song, 16);
    writeSilence(other, 16);
    QFile sheet(dir.filePath("album.cue"));
    QVERIFY(sheet.open(QIODevice::WriteOnly));
    sheet.write("FILE \"album.wav\" WAVE\n TRACK 01 AUDIO\n INDEX 01 00:00:00\n"
                " TRACK 02 AUDIO\n INDEX 01 00:04:00\n TRACK 03 AUDIO\n INDEX 01 00:08:00\n");
    sheet.close();
    WinampWindow w;
    auto *pl = w.playlistWindow;
    pl->clearPlaylist();
    w.shuffleOn = w.repeatOn = w.crossfadeOn = false;
    w.setPluginVolume(0);
    QVERIFY(w.openCueSheet(sheet.fileName()));
    pl->setCurrentTrackIndex(1);
    w.playTrack(song);
    QTRY_VERIFY(w.player->position() > 4000 && w.player->position() < 6000);
    QCOMPARE(w.trackLengthMs(), qint64(4000));
#if defined(QT_DBUS_LIB)
    QCOMPARE(w.mprisPlayer->metadata().value("mpris:length").toLongLong(), qint64(4000000));
    w.mprisPlayer->Seek(-5000000);
    QVERIFY(w.player->position() >= 4000);
#endif
    w.stopPlayback();
    w.playOrResume();
    QTRY_VERIFY(w.player->position() > 4000 && w.player->position() < 6000);
    w.stopAfterCurrent = true;
    w.player->setPosition(8050);
    QTRY_VERIFY(!w.stopAfterCurrent);
    QCOMPARE(pl->playingTrackIndex(), 1);
    QCOMPARE(w.player->playbackState(), QMediaPlayer::StoppedState);

    w.playOrResume();
    w.setPluginVolume(100);
    w.fadeOnStopPause = true;
    w.fadeThenExecute([&] { w.stopPlayback(); });
    w.playFile(other);
    QVERIFY(!w.pendingFade);
    QTRY_COMPARE(w.trackLengthMs(), qint64(16000));
    QTRY_VERIFY(w.player->position() > 250);
    QCOMPARE(w.activeCueStartMs, qint64(0));
    QCOMPARE(w.activeCueEndMs, qint64(-1));
    pl->queueTrack(2);
    w.playNext();
    QCOMPARE(pl->playingTrackIndex(), 2);
    QCOMPARE(pl->queuedTrack(), -1);

    w.continuePlaybackOnStartup = true;
    w.setPluginVolume(0);
    QSettings settings(dir.filePath("resume.ini"), QSettings::IniFormat);
    w.writeSettings(settings);
    w.stopPlayback();
    for (int restart = 0; restart < 2; ++restart) {
        WinampWindow restored;
        restored.playlistWindow->clearPlaylist();
        restored.readSettings(settings);
        QCOMPARE(restored.playlistWindow->trackCount(), 3);
        QCOMPARE(restored.playlistWindow->playingTrackIndex(), 2);
        QCOMPARE(restored.activeCueStartMs, qint64(8000));
        restored.writeSettings(settings);
    }
}

void TestPlayback::testAbandonedFade() {
    if (QMediaDevices::defaultAudioOutput().isNull())
        QSKIP("Requires an audio output device");
    QTemporaryDir dir;
    writeSilence(dir.filePath("a.wav"), 16);
    writeSilence(dir.filePath("b.wav"), 16);
    WinampWindow w;
    w.setPluginVolume(0);
    w.shuffleOn = w.repeatOn = w.stopAfterCurrent = false;
    auto *pl = w.playlistWindow;
    pl->clearPlaylist();
    pl->addFolderAsync(dir.path(), true);
    w.stopPlayback();
    QTRY_COMPARE(pl->trackCount(), 2);
    QCOMPARE(w.player->playbackState(), QMediaPlayer::StoppedState);
    w.crossfadeOn = true;
    w.crossfadeSeconds = 5;
    pl->setCurrentTrackIndex(0);
    w.playTrack(pl->trackAt(0));
    QTRY_VERIFY(w.player->isSeekable() && w.nextPlayer->isSeekable());
    w.seekTrackMs(12000);
    QTRY_VERIFY(w.crossfadeActive && w.nextPlayer->position() > 200);
    w.player->pause();
    QCOMPARE(w.nextPlayer->playbackState(), QMediaPlayer::PausedState);
    QVERIFY(w.nextPlayer->position() > 0);
    w.playOrResume();
    w.seekTrackMs(1000);
    QTRY_VERIFY(!w.crossfadeActive);
    QCOMPARE(w.nextPlayer->position(), qint64(0));
}
#endif

void TestPlayback::testEditedSuccessor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto a = dir.filePath("a.wav");
    const auto b = dir.filePath("b.wav");
    const auto c = dir.filePath("c.wav");
    for (const auto &path : {a, b, c}) writeSilence(path, 1);
    WinampWindow w;
    w.shuffleOn = w.repeatOn = w.stopAfterCurrent = false;
    auto *pl = w.playlistWindow;
    pl->clearPlaylist();
    pl->addTrack(a);
    pl->addTrack(b);
    pl->setCurrentTrackIndex(0);
    pl->notePlayingTrack(a);
    w.currentFile = a;
    w.preloadNextTrack();
    QVERIFY(w.preloadMatches(w.successorIndex()));
    pl->clearPlaylist();
    pl->addTrack(a);
    pl->addTrack(c);
    pl->setCurrentTrackIndex(1);
    QCOMPARE(w.successorIndex(), 1);
    QVERIFY(!w.preloadMatches(w.successorIndex()));
    auto *original = w.player;
    w.handleActiveMediaStatus(original, QMediaPlayer::EndOfMedia);
    QCOMPARE(w.player, original);
    QCOMPARE(w.currentFile, c);
    QCOMPARE(waSource(w.player), QUrl::fromLocalFile(c));
    QCOMPARE(pl->playingTrackIndex(), 1);
    QVERIFY(waSource(w.nextPlayer).isEmpty());

    w.repeatOn = true;
    w.preloadNextTrack();
    QCOMPARE(w.successorIndex(), 0);
    QVERIFY(w.preloadMatches(0));
    pl->clearPlaylist();
    w.handleActiveMediaStatus(original, QMediaPlayer::EndOfMedia);
    QCOMPARE(w.player, original);
    QVERIFY(waSource(w.nextPlayer).isEmpty());
}

void TestPlayback::testTerminalSpectrum() {
    WinampWindow w;
    for (int band = 0; band < 19; ++band)
        w.spectrumData[band] = float(band + 1) / 19;
    QSet<int> seen;
    for (int col = 0; col < 56; ++col) {
        const float level = w.tuiSpectrum(col, 56);
        QVERIFY(level > 0);
        seen.insert(qRound(level * 19));
    }
    QCOMPARE(seen.size(), 19);
    QCOMPARE(w.tuiSpectrum(55, 56), 1.f);
}

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
void TestPlayback::testSurroundSinkReuse() {
    if (QMediaDevices::defaultAudioOutput().isNull())
        QSKIP("Requires an audio output device");
    WinampWindow w;
    w.balance = 40;
    w.setPluginVolume(0);
    QAudioFormat format;
    format.setSampleRate(48000);
    format.setSampleFormat(QAudioFormat::Float);
    auto feed = [&](int channels) {
        format.setChannelCount(channels);
        QAudioBuffer block(512, format);
        std::fill_n(block.data<float>(), block.sampleCount(), 0.f);
        w.processAudioBuffer(block);
    };
    feed(6);
    QPointer<QAudioSink> stereo = w.audioSink;
    QVERIFY(stereo);
    QCOMPARE(w.eqChannels, 2);
    feed(6);
    feed(8);
    feed(2);
    QVERIFY(stereo && stereo.data() == w.audioSink);
    feed(1);
    QVERIFY(!stereo);
    QCOMPARE(w.eqChannels, 1);
    for (auto type : {QAudioFormat::Int32, QAudioFormat::UInt8}) {
        format.setSampleFormat(type);
        QAudioBuffer input(512, format);
        if (type == QAudioFormat::Int32)
            std::fill_n(input.data<qint32>(), 512, 1073741824);
        else
            std::fill_n(input.data<quint8>(), 512, 192);
        if (w.eqWindow->isEnabled()) w.eqWindow->tryToggleEnabled();
        w.processAudioBuffer(input);
        QVERIFY(qAbs(w.eqDspFloatBuf[0] - 0.5f) < 0.01f);
    }
}

void TestPlayback::testIntegerMeterScaling() {
    WinampWindow w;
    QAudioFormat format;
    format.setSampleRate(44100);
    format.setChannelCount(1);
    format.setSampleFormat(QAudioFormat::Int16);
    QAudioBuffer ints(512, format);
    format.setSampleFormat(QAudioFormat::Float);
    QAudioBuffer floats(512, format);
    for (int i = 0; i < 512; ++i) {
        ints.data<qint16>()[i] = i % 4 < 2 ? 16384 : -16384;
        floats.data<float>()[i] = i % 4 < 2 ? .5f : -.5f;
    }
    w.updateMeters(ints, 1, 512);
    QCOMPARE(w.oscData[0], .5f);
    QCOMPARE(w.oscData[2], -.5f);
    const float level = w.vuData[0];
    // Four samples per period place the tone at FFT bin 128 (101..136).
    const float peak = w.spectrumData[13];
    QVERIFY(peak > 0);
    w.updateMeters(floats, 1, 512);
    QCOMPARE(w.vuData[0], level);
    QCOMPARE(w.spectrumData[13], peak);
    for (auto type : {QAudioFormat::Int32, QAudioFormat::UInt8}) {
        format.setSampleFormat(type);
        QAudioBuffer block(512, format);
        for (int i = 0; i < 512; ++i) {
            const int sign = i % 4 < 2 ? 1 : -1;
            if (type == QAudioFormat::Int32) block.data<qint32>()[i] = sign * 1073741824;
            else block.data<quint8>()[i] = 128 + sign * 64;
        }
        w.resetMeters();
        w.updateMeters(block, 1, 512);
        QCOMPARE(w.oscData[2], -.5f);
        QCOMPARE(w.vuData[0], level);
        QCOMPARE(w.spectrumData[13], peak);
    }
}
#endif

void TestPlayback::testGaplessSwapFollowsActivePlayer() {
    WinampWindow window;
    window.shuffleOn = false;
    window.repeatOn = false;
    window.repeatTrack = false;
    window.stopAfterCurrent = false;
    QVERIFY(!window.crossfadeOn);
    QVERIFY(!window.crossfadeActive);

    PlaylistWindow *playlist = window.playlistWindow;
    playlist->addTrack("http://example.com/a.mp3");
    playlist->addTrack("http://example.com/b.mp3");
    playlist->setCurrentTrackIndex(0);
    window.currentFile = QStringLiteral("http://example.com/a.mp3");

    QMediaPlayer *original = window.player;
    QMediaPlayer *preloaded = window.nextPlayer;
    waSetSource(original, QUrl(QStringLiteral("http://example.com/a.mp3")));
    waSetSource(preloaded, QUrl(QStringLiteral("http://example.com/b.mp3")));
    window.player->setVideoOutput(window.videoWindow->getVideoWidget());

    window.handleActiveMediaStatus(original, QMediaPlayer::EndOfMedia);

    QCOMPARE(window.player, preloaded);
    QCOMPARE(window.nextPlayer, original);
    QVERIFY(!window.crossfadeActive);
    QCOMPARE(window.crossfadeOutGain, 1.f);
    QCOMPARE(window.currentFile, QStringLiteral("http://example.com/b.mp3"));
    QCOMPARE(playlist->currentTrackIndex(), 1);
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QCOMPARE(window.player->videoOutput(), static_cast<QObject *>(window.videoWindow->getVideoWidget()));
    QCOMPARE(window.nextPlayer->videoOutput(), static_cast<QObject *>(nullptr));
#endif
    // The track that just finished must not stay queued on the idle player.
    QVERIFY(waSource(window.nextPlayer).isEmpty());
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QVERIFY(window.mprisPlayer);
    QCOMPARE(window.mprisPlayer->activePlayer(), window.player);
    QCOMPARE(window.mprisPlayer->activeAudioOutput(), window.audioOutput);
#endif

    // A late status event from the idle player must not swap back or skip.
    window.handleActiveMediaStatus(original, QMediaPlayer::EndOfMedia);
    QCOMPARE(window.player, preloaded);
    QCOMPARE(window.currentFile, QStringLiteral("http://example.com/b.mp3"));
    QCOMPARE(playlist->currentTrackIndex(), 1);
}

void TestPlayback::testGaplessClearsStaleSuccessor() {
    WinampWindow window;
    window.shuffleOn = false;
    window.repeatOn = false;
    window.repeatTrack = false;

    PlaylistWindow *playlist = window.playlistWindow;
    playlist->addTrack("http://example.com/only.mp3");
    playlist->setCurrentTrackIndex(0);
    waSetSource(window.nextPlayer, QUrl(QStringLiteral("http://example.com/stale.mp3")));

    window.preloadNextTrack();
    QVERIFY(waSource(window.nextPlayer).isEmpty());

    playlist->addTrack("http://example.com/next.mp3");
    window.preloadNextTrack();
    QCOMPARE(waSource(window.nextPlayer).toString(), QStringLiteral("http://example.com/next.mp3"));

    window.shuffleOn = true;
    window.preloadNextTrack();
    QVERIFY(waSource(window.nextPlayer).isEmpty());
}

void TestPlayback::testSettingsWrite() {
    WinampWindow window;
    window.volume = 123;
    window.balance = -40;
    window.shuffleOn = true;
    window.repeatOn = true;

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ini = dir.filePath("winamp.ini");
    {
        QSettings s(ini, QSettings::IniFormat);
        window.writeSettings(s);
    }
    QSettings loaded(ini, QSettings::IniFormat);
    loaded.beginGroup("Playback");
    QCOMPARE(loaded.value("volume").toInt(), 123);
    QCOMPARE(loaded.value("balance").toInt(), -40);
    QCOMPARE(loaded.value("shuffle").toBool(), true);
    QCOMPARE(loaded.value("repeat").toBool(), true);
    loaded.endGroup();
}

void TestPlayback::testLocalPlaylistEnqueuesEveryEntry() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir(dir.path()).mkpath(QStringLiteral("sub"));
    QFile song(dir.filePath(QStringLiteral("b.mp3")));
    QVERIFY(song.open(QIODevice::WriteOnly));
    song.write("x");
    song.close();
    QFile nested(dir.filePath(QStringLiteral("sub/c.mp3")));
    QVERIFY(nested.open(QIODevice::WriteOnly));
    nested.write("y");
    nested.close();
    QFile pls(dir.filePath(QStringLiteral("list.pls")));
    QVERIFY(pls.open(QIODevice::WriteOnly));
    pls.write("[playlist]\n"
              "File1=http://example.com/a.mp3\n"
              "Title1=Nope\n"
              "File2=b.mp3\n"
              "File3=sub/c.mp3\n"
              "NumberOfEntries=3\n");
    pls.close();

    WinampWindow window;
    const auto started = std::make_shared<bool>(false);
    window.resolveLocalPlaylistFile(pls.fileName(), 0, window.playbackGeneration, started);
    QCOMPARE(window.playlistWindow->trackCount(), 3);
    QCOMPARE(window.playlistWindow->trackAt(0), QStringLiteral("http://example.com/a.mp3"));
    QCOMPARE(window.playlistWindow->trackAt(1), song.fileName());
    QCOMPARE(window.playlistWindow->trackAt(2), nested.fileName());
    QCOMPARE(window.playlistWindow->currentTrackIndex(), 0);
    QVERIFY(*started);
}

void TestPlayback::testPreviousMatchesNextWrap() {
    WinampWindow window;
    window.shuffleOn = false;
    window.repeatOn = false;
    PlaylistWindow *playlist = window.playlistWindow;
    playlist->addTrack(QStringLiteral("http://example.com/a.mp3"));
    playlist->addTrack(QStringLiteral("http://example.com/b.mp3"));
    playlist->addTrack(QStringLiteral("http://example.com/c.mp3"));
    playlist->setCurrentTrackIndex(0);

    window.playPrevious();
    QCOMPARE(playlist->currentTrackIndex(), 0);

    window.repeatOn = true;
    window.playPrevious();
    QCOMPARE(playlist->currentTrackIndex(), 2);

    window.repeatOn = false;
    playlist->setCurrentTrackIndex(2);
    window.playNext();
    QCOMPARE(playlist->currentTrackIndex(), 2);
    window.repeatOn = true;
    window.playNext();
    QCOMPARE(playlist->currentTrackIndex(), 0);

    window.shuffleOn = true;
    window.repeatOn = false;
    playlist->setCurrentTrackIndex(1);
    playlist->notePlayingTrack(QStringLiteral("http://example.com/b.mp3"));
    window.playPrevious();
    QVERIFY(playlist->currentTrackIndex() != 1);
    QVERIFY(playlist->currentTrackIndex() >= 0);
    QVERIFY(playlist->currentTrackIndex() < 3);
}

void TestPlayback::testRepeatCyclesOffAllOne() {
    WinampWindow window;
    // Stale repeat-one flag with repeat off used to make the next click
    // land on repeat-one. The cycle treats that as off.
    window.repeatOn = false;
    window.repeatTrack = true;

    window.cycleRepeat();
    QVERIFY(window.repeatOn);
    QVERIFY(!window.repeatTrack);

    window.cycleRepeat();
    QVERIFY(window.repeatOn);
    QVERIFY(window.repeatTrack);

    window.cycleRepeat();
    QVERIFY(!window.repeatOn);
    QVERIFY(!window.repeatTrack);

    window.cycleRepeat();
    QVERIFY(window.repeatOn);
    QVERIFY(!window.repeatTrack);
}

void TestPlayback::testCrossfadeOffStillGapless() {
    WinampWindow window;
    window.crossfadeOn = false;
    window.crossfadeSeconds = 3;
    window.shuffleOn = false;
    window.repeatOn = false;
    window.repeatTrack = false;
    PlaylistWindow *playlist = window.playlistWindow;
    playlist->addTrack(QStringLiteral("http://example.com/a.mp3"));
    playlist->addTrack(QStringLiteral("http://example.com/b.mp3"));
    playlist->setCurrentTrackIndex(0);
    playlist->notePlayingTrack(QStringLiteral("http://example.com/a.mp3"));
    QMediaPlayer *original = window.player;
    QMediaPlayer *preloaded = window.nextPlayer;
    waSetSource(preloaded, QUrl(QStringLiteral("http://example.com/b.mp3")));
    window.handleActiveMediaStatus(original, QMediaPlayer::EndOfMedia);
    QCOMPARE(window.player, preloaded);
    QVERIFY(!window.crossfadeActive);
    window.tickCrossfade();
    QVERIFY(!window.crossfadeActive);
}

void TestPlayback::testCrossfadeWouldStart() {
    WinampWindow window;
    window.shuffleOn = false;
    window.repeatOn = false;
    window.repeatTrack = false;
    window.crossfadeOn = false;
    window.crossfadeSeconds = 3;
    // Set the source directly: on Qt 6.8+ waSetSource() queues it behind any
    // load still in progress, which made this check timing-dependent.
    const QUrl next(QStringLiteral("http://example.com/next.mp3"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    waSourceGate().requests[window.nextPlayer].pending = false;
    window.nextPlayer->setSource(next);
#else
    waSetSource(window.nextPlayer, next);
#endif
    QVERIFY(waSource(window.nextPlayer).isValid());
    QVERIFY(!window.crossfadeWouldStart(100000, 102000));
    window.crossfadeOn = true;
    QVERIFY(window.crossfadeWouldStart(100000, 102000));
    QVERIFY(!window.crossfadeWouldStart(0, 102000));
    window.crossfadeSeconds = 0;
    QVERIFY(!window.crossfadeWouldStart(100000, 102000));
    window.crossfadeSeconds = 3;
    window.shuffleOn = true;
    QVERIFY(!window.crossfadeWouldStart(100000, 102000));
}

void TestPlayback::testManualNextSkipsCrossfade() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile a(dir.filePath(QStringLiteral("a.mp3")));
    QVERIFY(a.open(QIODevice::WriteOnly));
    a.write("a");
    a.close();
    QFile b(dir.filePath(QStringLiteral("b.mp3")));
    QVERIFY(b.open(QIODevice::WriteOnly));
    b.write("b");
    b.close();

    WinampWindow window;
    window.shuffleOn = false;
    window.repeatOn = false;
    window.crossfadeOn = true;
    window.crossfadeSeconds = 3;
    window.crossfadeActive = true;
    window.crossfadeOutGain = 0.2f;
    PlaylistWindow *playlist = window.playlistWindow;
    playlist->addTrack(a.fileName());
    playlist->addTrack(b.fileName());
    playlist->setCurrentTrackIndex(0);
    playlist->notePlayingTrack(a.fileName());
    window.playNext();
    QVERIFY(!window.crossfadeActive);
    QCOMPARE(window.crossfadeOutGain, 1.f);
    QCOMPARE(playlist->currentTrackIndex(), 1);
}

void TestPlayback::testEasyMoveAndCrossfadeSettings() {
    WinampWindow window;
    window.easyMove = true;
    window.crossfadeOn = true;
    window.crossfadeSeconds = 7;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("winamp.ini"));
    {
        QSettings s(ini, QSettings::IniFormat);
        window.writeSettings(s);
    }
    QSettings loaded(ini, QSettings::IniFormat);
    loaded.beginGroup(QStringLiteral("WindowState"));
    QCOMPARE(loaded.value(QStringLiteral("easyMove")).toBool(), true);
    loaded.endGroup();
    loaded.beginGroup(QStringLiteral("Preferences"));
    QCOMPARE(loaded.value(QStringLiteral("crossfade")).toBool(), true);
    QCOMPARE(loaded.value(QStringLiteral("crossfadeSeconds")).toInt(), 7);
    loaded.endGroup();
}

void TestPlayback::testCueTrackBounds() {
    WinampWindow window;
    window.activeCueStartMs = 1000;
    window.activeCueEndMs = 5000;
    QCOMPARE(window.trackLengthMs(), qint64(4000));
    QVERIFY(!window.cueEndReached(4999));
    QVERIFY(window.cueEndReached(5000));
    window.seekDragPos = 1500;
    QCOMPARE(window.shownPosition(), qint64(1500));
    int key = 0;
    unsigned mods = 0;
    QVERIFY(GlobalHotkeys::parseSequence(QStringLiteral("Ctrl+Alt+P"), &key, &mods));
    QCOMPARE(key, int(Qt::Key_P));
    QCOMPARE(mods, 1u | 2u);
    GlobalHotkeys hotkeys;
    QVERIFY(hotkeys.availabilityNote().contains(QStringLiteral("MPRIS")));
    hotkeys.setBinding(GlobalHotkeys::PlayPause, false, QStringLiteral("Ctrl+Alt+P"));
    hotkeys.apply();
    QVERIFY(!hotkeys.portalActive());
    QVERIFY(!hotkeys.x11Active());
}

void TestPlayback::testMprisVolumeAndOpenUri() {
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    WinampWindow window;
    QVERIFY(window.mprisPlayer);
    window.volume = 40;
    window.mprisPlayer->setVolume(1.0);
    QCOMPARE(window.volume, 255);
    QCOMPARE(window.getPluginVolume(), 255);
    window.applyVolume();
    QCOMPARE(window.volume, 255);
    QCOMPARE(window.mprisPlayer->volume(), 1.0);

    window.mprisPlayer->setVolume(0.0);
    QCOMPARE(window.volume, 0);

    const quint64 before = window.playbackGeneration;
    window.mprisPlayer->OpenUri(QStringLiteral("https://example.com/stream.mp3"));
    QVERIFY(window.playbackGeneration > before);
    QCOMPARE(window.pendingStreamUrl, QUrl(QStringLiteral("https://example.com/stream.mp3")));

    window.mprisPlayer->OpenUri(QStringLiteral("ftp://example.com/nope.mp3"));
    QCOMPARE(window.pendingStreamUrl, QUrl(QStringLiteral("https://example.com/stream.mp3")));
#else
    QSKIP("MPRIS is built for Qt 6 with DBus");
#endif
}

void TestPlayback::testStalePlaybackCallback() {
    WinampWindow window;
    const quint64 before = window.playbackGeneration;
    window.playUrl(QStringLiteral("http://example.test/a.mp3"));
    const quint64 firstRequest = window.playbackGeneration;
    QVERIFY(firstRequest > before);
    QVERIFY(window.playbackCallbackCurrent(firstRequest));

    window.playUrl(QStringLiteral("http://example.test/b.mp3"));
    QVERIFY(window.playbackGeneration > firstRequest);
    QVERIFY(!window.playbackCallbackCurrent(firstRequest));
    QVERIFY(window.playbackCallbackCurrent(window.playbackGeneration));
}

static QAction *findVideoAction(QMenu *menu, const QString &text) {
    for (QAction *action : menu->actions()) {
        if (action->text() == text)
            return action;
        if (action->menu()) {
            if (QAction *nested = findVideoAction(action->menu(), text))
                return nested;
        }
    }
    return nullptr;
}

void TestPlayback::testVideoWindowMenuState() {
    VideoWindow window;
    window.setNativeVideoSize(QSize(640, 480));
    QCOMPARE(window.sizePercent(), 100);
    QVERIFY(window.keepAspect());
    QVERIFY(!window.alwaysOnTop());

    QMenu *menu = window.createContextMenu();
    QVERIFY(findVideoAction(menu, QStringLiteral("Fullscreen\tAlt+Enter")));
    QVERIFY(findVideoAction(menu, QStringLiteral("Play/Pause")));
    QVERIFY(findVideoAction(menu, QStringLiteral("Stop")));
    QVERIFY(findVideoAction(menu, QStringLiteral("Previous")));
    QVERIFY(findVideoAction(menu, QStringLiteral("Next")));
    QVERIFY(findVideoAction(menu, QStringLiteral("Close")));

    int pauses = 0;
    int closes = 0;
    QObject::connect(&window, &VideoWindow::playPauseRequested, [&] { ++pauses; });
    QObject::connect(&window, &VideoWindow::closeRequested, [&] { ++closes; });

    findVideoAction(menu, QStringLiteral("50%"))->trigger();
    QCOMPARE(window.sizePercent(), 50);
    QCOMPARE(window.width(), 320 + VideoBmpLayout::leftW + VideoBmpLayout::rightW);
    QCOMPARE(window.height(), 240 + VideoBmpLayout::titleH + VideoBmpLayout::bottomH);

    findVideoAction(menu, QStringLiteral("200%"))->trigger();
    QCOMPARE(window.sizePercent(), 200);
    QCOMPARE(window.width(), 1280 + VideoBmpLayout::leftW + VideoBmpLayout::rightW);
    QCOMPARE(window.height(), 960 + VideoBmpLayout::titleH + VideoBmpLayout::bottomH);

    QAction *aspect = findVideoAction(menu, QStringLiteral("Keep aspect ratio"));
    QVERIFY(aspect->isChecked());
    aspect->trigger();
    QVERIFY(!window.keepAspect());

    QAction *top = findVideoAction(menu, QStringLiteral("Always on top"));
    QVERIFY(!top->isChecked());
    top->trigger();
    QVERIFY(window.alwaysOnTop());
    QVERIFY(window.windowFlags().testFlag(Qt::WindowStaysOnTopHint));

    findVideoAction(menu, QStringLiteral("Play/Pause"))->trigger();
    QCOMPARE(pauses, 1);
    findVideoAction(menu, QStringLiteral("Close"))->trigger();
    QCOMPARE(closes, 1);
    QVERIFY(!window.isVisible());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings settings(dir.filePath(QStringLiteral("winamp.conf")), QSettings::IniFormat);
    window.saveSettings(settings);
    settings.sync();
    VideoWindow restored;
    restored.setNativeVideoSize(QSize(640, 480));
    restored.loadSettings(settings);
    QCOMPARE(restored.sizePercent(), 200);
    QCOMPARE(restored.width(), 1280 + VideoBmpLayout::leftW + VideoBmpLayout::rightW);
    QVERIFY(!restored.keepAspect());
    QVERIFY(restored.alwaysOnTop());
    menu->deleteLater();
}

void TestPlayback::testVideoFrameSpritesAndFallback() {
    QPixmap video(QFINDTESTDATA("../skins/default/video.bmp"));
    QVERIFY(!video.isNull());
    QVERIFY(VideoBmpLayout::fits(video.size()));
    QCOMPARE(video.size(), QSize(234, 119));
    QCOMPARE(resolveVideoFrame(true, true), VideoFrameKind::VideoBmp);
    QCOMPARE(resolveVideoFrame(false, true), VideoFrameKind::Pledit);
    QCOMPARE(resolveVideoFrame(false, false), VideoFrameKind::None);
    QPixmap pledit(QFINDTESTDATA("../skins/default/Pledit.bmp"));
    QVERIFY(!pledit.isNull());
    QVERIFY(!VideoBmpLayout::fits(QSize()));
}

void TestPlayback::testVideoStaysAttachedWhenAlwaysOnTop() {
    WinampWindow window;
    window.videoWindow->show();
    QVERIFY(window.videoWindow->windowHandle());
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QObject *before = window.player->videoOutput();
    QVERIFY(before);
    QCOMPARE(before, static_cast<QObject *>(window.videoWindow->getVideoWidget()));
#endif
    QMenu *menu = window.videoWindow->createContextMenu();
    QAction *top = findVideoAction(menu, QStringLiteral("Always on top"));
    QVERIFY(top);
    top->trigger();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QCOMPARE(window.player->videoOutput(), before);
#endif
    QVERIFY(window.videoWindow->alwaysOnTop());
    top->trigger();
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QCOMPARE(window.player->videoOutput(), before);
#endif
    QVERIFY(!window.videoWindow->alwaysOnTop());
    menu->deleteLater();
}

QTEST_MAIN(TestPlayback)
#include "test_playback.moc"
