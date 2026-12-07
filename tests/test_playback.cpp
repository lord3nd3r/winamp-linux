#include <QtTest>
#include <QObject>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QSettings>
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
    const QString root = QString::fromUtf8(QT_TESTCASE_SOURCEDIR);
    QPixmap video(root + QStringLiteral("/skins/default/video.bmp"));
    QVERIFY2(!video.isNull(), qPrintable(root));
    QVERIFY(VideoBmpLayout::fits(video.size()));
    QCOMPARE(video.size(), QSize(234, 119));
    QCOMPARE(resolveVideoFrame(true, true), VideoFrameKind::VideoBmp);
    QCOMPARE(resolveVideoFrame(false, true), VideoFrameKind::Pledit);
    QCOMPARE(resolveVideoFrame(false, false), VideoFrameKind::None);
    QPixmap pledit(root + QStringLiteral("/skins/default/Pledit.bmp"));
    QVERIFY(!pledit.isNull());
    QVERIFY(!VideoBmpLayout::fits(QSize()));
}

void TestPlayback::testVideoStaysAttachedWhenAlwaysOnTop() {
    WinampWindow window;
    window.videoWindow->show();
    QVERIFY(window.videoWindow->windowHandle());
    QObject *before = window.player->videoOutput();
    QVERIFY(before);
    QCOMPARE(before, static_cast<QObject *>(window.videoWindow->getVideoWidget()));
    QMenu *menu = window.videoWindow->createContextMenu();
    QAction *top = findVideoAction(menu, QStringLiteral("Always on top"));
    QVERIFY(top);
    top->trigger();
    QCOMPARE(window.player->videoOutput(), before);
    QVERIFY(window.videoWindow->alwaysOnTop());
    top->trigger();
    QCOMPARE(window.player->videoOutput(), before);
    QVERIFY(!window.videoWindow->alwaysOnTop());
    menu->deleteLater();
}

QTEST_MAIN(TestPlayback)
#include "test_playback.moc"
