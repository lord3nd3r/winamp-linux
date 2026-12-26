#pragma once
#include <QWidget>
#include <QMediaPlayer>
#include <QMediaMetaData>
#include <QAudioOutput>
#include <QVideoWidget>
#include <QTimer>
#include <QFont>
#include <QFontMetrics>
#include <QSystemTrayIcon>
#include <QSettings>
#include <QRandomGenerator>
#include <QMessageBox>
#include <QFileDialog>
#include <QInputDialog>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QUrlQuery>
#include <QApplication>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QHostAddress>
#include <QHostInfo>
#include <QToolTip>
#include <functional>
#include <memory>
#include <sys/resource.h>

#include "compat.h"
#include "constants.h"   // loadVisColors used by WinampBitmaps
#include "winamp_bitmaps.h"
#include "eq_dsp.h"
#include "bookmark_manager.h"
#include "recent_files.h"
#include "translator.h"
#include "dialogs.h"
#include "preferences.h"
#include "modern_skin.h"
#include "inline_avs.h"
#include "playlist.h"
#include "cue_sheet.h"
#include "disc.h"
#include "chiptune_player.h"
#include "global_hotkeys.h"
#include "equalizer.h"
#include "video.h"
#include "milkdrop.h"
#include "media_library.h"
#include "tag_metadata.h"

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QAudioBufferOutput>
#endif
#include <QAudioBuffer>
#include <QAudioSink>
#include <QAudioDevice>
#include <QMediaDevices>
#include <QVideoSink>
#endif

#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QDBusConnection>
#include "mpris2_adaptors.h"
#endif

class WinampWindow : public QWidget {
    Q_OBJECT
    friend class TestPlayback;
public:
    WinampWindow(QWidget *parent = nullptr) : QWidget(parent), dragPosition(0,0), isDragging(false),
                 volume(200), hoveredButton(-1), pressedButton(-1),
                 shuffleOn(false), repeatOn(false), eqBtnOn(false), plBtnOn(false),
                 repeatTrack(false), stopAfterCurrent(false),
                 isDraggingVolume(false), isDraggingPos(false), isDraggingBalance(false), 
                 scrollOffset(0), balance(0),
                 doubleSize(false), shadeMode(false), alwaysOnTop(false),
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                 visMode(1)
#else
                 visMode(0)
#endif
                 {
        setFixedSize(275, 116);
        setWindowTitle(QString::fromUtf8(kWinampWindowTitle));
        setWindowFlags(Qt::FramelessWindowHint);
        setWindowIcon(QApplication::windowIcon().isNull() ? createFallbackAppIcon() : QApplication::windowIcon());
        setAttribute(Qt::WA_TranslucentBackground, false);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setAcceptDrops(true);  // Accept drag-drop on main window too
        
        // Initialize visualization state
        resetMeters();
        
        // Initialize easter egg state
        memset(eggStr, 0, sizeof(eggStr));
        eggStat = 0;
        
        // Setup audio — dual path:
        // 1) QAudioOutput for direct playback (used as fallback / when EQ is off)
        // 2) QAudioBufferOutput → EQ10 DSP → QAudioSink (when EQ is on)
        player = new QMediaPlayer(this);
        audioOutput = waCreateAudioOutput(this);
        waAttachAudioOutput(player, audioOutput);
        waSetOutputVolume(player, audioOutput, volume / 255.0f);
        
        // Setup second player for gapless playback
        nextPlayer = new QMediaPlayer(this);
        nextAudioOutput = waCreateAudioOutput(this);
        waAttachAudioOutput(nextPlayer, nextAudioOutput);
        waSetOutputVolume(nextPlayer, nextAudioOutput, volume / 255.0f);
        usingNextPlayer = false;
        
        // Initialize EQ DSP state
        memset(eqState, 0, sizeof(eqState));
        eqSampleRate = 0;
        eqChannels = 0;
        eqDspActive = false;
        
        // Setup audio buffer output for visualization + EQ DSP
    #if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        audioBufferOutput = new QAudioBufferOutput(this);
        player->setAudioBufferOutput(audioBufferOutput);
        connect(audioBufferOutput, &QAudioBufferOutput::audioBufferReceived,
            this, &WinampWindow::processAudioBuffer);
    #endif
        
        chiptunePlayer = new Chiptune::Player(this);
        chiptunePlayer->pcmProcessor = [this](float *samples, int frames, int sampleRate) {
            processChiptunePcm(samples, frames, sampleRate);
        };
        connect(chiptunePlayer, &Chiptune::Player::playbackStateChanged,
                this, [this](QMediaPlayer::PlaybackState state) {
            if (state != QMediaPlayer::PlayingState) {
                memset(spectrumData, 0, sizeof(spectrumData));
                memset(oscData, 0, sizeof(oscData));
                vuData[0] = vuData[1] = 0.0f;
            }
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            if (mprisPlayer)
                mprisPlayer->notifyStateChanged();
#endif
            update();
        });
        connect(chiptunePlayer, &Chiptune::Player::trackFinished,
                this, &WinampWindow::onChiptuneTrackFinished);

        // System tray icon (matches Windows SYSTRAY.cpp)
        setupSystemTray();
        
        // MPRIS2 D-Bus integration — Linux desktop media keys and remote control
        // (equivalent to Windows global hotkeys + WM_COMMAND remote control)
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        new Mpris2RootAdaptor(this);
        mprisPlayer = new Mpris2PlayerAdaptor(player, audioOutput, this);
        mprisPlayer->trackLength = [this] { return trackLengthMs(); };
        mprisPlayer->trackPosition = [this] { return trackPositionMs(); };
        mprisPlayer->seekTrack = [this](qint64 ms) { seekTrackMs(ms); };
        mprisPlayer->playTrack = [this] { playOrResume(false); };
        mprisPlayer->pauseTrack = [this] { pausePlayback(); };
        mprisPlayer->stopTrack = [this] { stopPlayback(); };
        mprisPlayer->playbackStatusOverride = [this]() -> QString {
            if (!chiptuneActive || !chiptunePlayer)
                return {};
            switch (chiptunePlayer->playbackState()) {
                case QMediaPlayer::PlayingState: return QStringLiteral("Playing");
                case QMediaPlayer::PausedState: return QStringLiteral("Paused");
                default: return QStringLiteral("Stopped");
            }
        };
        mprisPlayer->metadataOverride = [this]() -> QVariantMap {
            if (!chiptuneActive || !chiptunePlayer || !chiptunePlayer->isLoaded())
                return {};
            QVariantMap map;
            const QUrl url = QUrl::fromLocalFile(currentFile);
            const QString token = QString::fromLatin1(url.toString().toUtf8().toHex());
            map[QStringLiteral("mpris:trackid")] = QVariant::fromValue(
                QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/Track/") + token));
            const qint64 durMs = chiptunePlayer->duration();
            if (durMs > 0)
                map[QStringLiteral("mpris:length")] = durMs * 1000;
            const Chiptune::Metadata &cm = chiptunePlayer->metadata();
            const QString title = !cm.title.isEmpty() ? cm.title : QFileInfo(currentFile).completeBaseName();
            if (!title.isEmpty())
                map[QStringLiteral("xesam:title")] = title;
            if (!cm.artist.isEmpty())
                map[QStringLiteral("xesam:artist")] = QStringList{cm.artist};
            if (!cm.album.isEmpty())
                map[QStringLiteral("xesam:album")] = cm.album;
            map[QStringLiteral("xesam:url")] = url.toString();
            return map;
        };
        QDBusConnection dbus = QDBusConnection::sessionBus();
        dbus.registerObject("/org/mpris/MediaPlayer2", this);
        dbus.registerService("org.mpris.MediaPlayer2.winamp");
#endif
        
        // Update timer (50ms = 20fps like original)
        timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, &WinampWindow::updateDisplay);
        timer->start(50);
        
        // Scroll timer for song title
        scrollTimer = new QTimer(this);
        connect(scrollTimer, &QTimer::timeout, this, [this]() {
            scrollOffset++;
            update();
        });
        scrollTimer->start(150);
        
        // Both players stay connected. Gapless playback swaps the pointers, so a
        // connection made only on the original object would keep end-of-track,
        // metadata, and video events on the idle player.
        watchPlayer(player);
        watchPlayer(nextPlayer);
        
        // Create playlist and EQ windows
        playlistWindow = new PlaylistWindow(this);
        connect(playlistWindow, &PlaylistWindow::trackDoubleClicked, this, &WinampWindow::playTrack);
        eqWindow = new EqualizerWindow(this);
        hotkeys = new GlobalHotkeys(this);
        connect(hotkeys, &GlobalHotkeys::triggered, this, [this](int action) {
            handleGlobalHotkey(action);
        });

        // Tray Exit, MPRIS Quit, and the terminal UI call QApplication::quit()
        // without closing this window, so closeEvent never runs. aboutToQuit
        // still fires while the windows are alive.
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() { saveAllSettings(); });
        
        // Create video window (hidden by default)
        videoWindow = new VideoWindow(this);
        videoWindow->hide();
        player->setVideoOutput(videoWindow->getVideoWidget());
        connect(videoWindow, &VideoWindow::playPauseRequested, this, [this] { playOrResume(); });
        connect(videoWindow, &VideoWindow::stopRequested, this, [this] {
            if (player) stopPlayback();
            update();
        });
        connect(videoWindow, &VideoWindow::previousRequested, this, [this] { playPrevious(); });
        connect(videoWindow, &VideoWindow::nextRequested, this, [this] { playNext(); });
        connect(videoWindow, &VideoWindow::closeRequested, this, [this] {
            playingVideoFile = false;
            discChapterNav = false;
            if (player)
                stopPlayback();
            update();
        });
        connect(videoWindow, &VideoWindow::videoOutputLost, this, [this] { reattachVideoOutput(); });
        
        // Create media library window (hidden by default)
        mediaLibraryWindow = new MediaLibraryWindow(this);
        mediaLibraryWindow->hide();
        {
            // Match the skin the player starts with (archives are extracted for loading)
            QSettings skinSettings(configPath(), QSettings::IniFormat);
            const QString savedSkin = skinSettings.value("skin").toString();
            const QString startupSkin = resolveSkinForLoad(savedSkin);
            if (!startupSkin.isEmpty() && !isModernSkinDir(startupSkin))
                mediaLibraryWindow->setSkinPath(startupSkin);
        }
        connect(mediaLibraryWindow, &MediaLibraryWindow::addToPlaylist, this, [this](const QString &path) {
            playlistWindow->addTrack(path);
        });
        connect(mediaLibraryWindow, &MediaLibraryWindow::addToPlaylistRecursive, this, [this](const QString &dirPath) {
            // Add all audio files in directory recursively
            QStringList queue;
            queue << dirPath;
            while (!queue.isEmpty()) {
                QString currentDir = queue.takeFirst();
                QDir dir(currentDir);
                
                // Add audio/media files
                QStringList filters = mediaDirectoryFilters();
                QFileInfoList files = dir.entryInfoList(filters, QDir::Files);
                for (const QFileInfo &file : files) {
                    playlistWindow->addTrack(file.absoluteFilePath());
                }
                
                // Add subdirectories to queue
                QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
                for (const QFileInfo &subdir : subdirs) {
                    queue << subdir.absoluteFilePath();
                }
            }
        });
        
        // Hide EQ and playlist when video goes fullscreen (like Milkdrop)
        connect(videoWindow, &VideoWindow::fullscreenChanged, this, [this](bool fs) {
            if (fs) {
                // Entering fullscreen - hide main, EQ, and playlist
                hide();
                eqWindow->hide();
                playlistWindow->hide();
            } else {
                // Exiting fullscreen - restore visibility based on previous state
                show();
                if (eqBtnOn && !modernSkin.layout.hasEq) eqWindow->show();
                if (plBtnOn && !modernSkin.layout.hasPlaylist) playlistWindow->show();
            }
        });
        
        // Position windows: EQ below main, playlist to the right of main (docked)
        eqWindow->dockBelowMain();
        playlistWindow->dockRightOfMain();
        
        // Load bookmarks and recent files
        BookmarkManager::instance().load();
        RecentFilesManager::instance().load();
        
        // Load saved settings (overrides defaults above)
        loadAllSettings();
    }

    // Keep docked EQ / playlist glued to the main window (Winamp 2.x sticky stack).
    void reflowDockedWindows() {
        if (eqWindow && eqWindow->isVisible() && eqWindow->isSnapped())
            eqWindow->followMain();
        if (playlistWindow && playlistWindow->isVisible() && playlistWindow->isSnapped())
            playlistWindow->followMain();
        if (videoWindow && videoWindow->isVisible())
            videoWindow->followMain();
    }
    
    ~WinampWindow() {
        // QMediaPlayer's destructor cancels a load that is still opening.
        // On Qt 6.8+ that cancel segfaults inside FFmpeg. Drop in-flight
        // callbacks, then let each open finish before the player is destroyed.
        retiring = true;
        ++playbackGeneration;
        if (timer)
            timer->stop();
        if (scrollTimer)
            scrollTimer->stop();
        if (player) {
            QObject::disconnect(player, nullptr, this, nullptr);
            waSetSource(player, QUrl());
        }
        if (nextPlayer)
            QObject::disconnect(nextPlayer, nullptr, this, nullptr);
        releaseCdPcm();
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        // QAudioBufferOutput keeps a raw QMediaPlayer*, and ~QMediaPlayer
        // does not clear it. After a gapless swap the buffer points at a
        // player that deleteChildren destroys first, so the buffer's
        // destructor calls setAudioBufferOutput on freed memory (SIGSEGV
        // once both HTTP opens have already failed). Detach and delete the
        // buffer while both players are still alive.
        if (player)
            player->setAudioBufferOutput(nullptr);
        if (nextPlayer)
            nextPlayer->setAudioBufferOutput(nullptr);
        delete audioBufferOutput;
        audioBufferOutput = nullptr;
#endif
        waReleaseMediaPlayer(player);
        waReleaseMediaPlayer(nextPlayer);
        player = nullptr;
        nextPlayer = nullptr;
        delete playlistWindow;
        delete eqWindow;
        delete videoWindow;
        delete mediaLibraryWindow;
    }

    bool openCueSheet(const QString &cuePath) {
        if (!playlistWindow)
            return false;
        CueSheet sheet;
        if (!loadCueSheetFile(cuePath, &sheet))
            return false;
        const int first = playlistWindow->trackCount();
        if (playlistWindow->addCueTracks(sheet) <= 0)
            return false;
        playlistWindow->setCurrentTrackIndex(first);
        playTrack(playlistWindow->trackAt(first));
        return true;
    }

    void playFile(const QString &file) {
        if (retiring || file.isEmpty() || !QFile::exists(file))
            return;
        if (isCuePath(file)) {
            openCueSheet(file);
            return;
        }
        const QString beside = isPlaylistPath(file) ? QString() : matchingCueForAudio(file);
        if (!beside.isEmpty() && openCueSheet(beside)) return;
        if (isPlaylistPath(file)) {
            const quint64 generation = ++playbackGeneration;
            cancelFade();
            playlistWindow->cancelFolderAutoplay();
            resolveLocalPlaylistFile(file, 0, generation, std::make_shared<bool>(false));
            return;
        }
        const int row = playlistWindow->allTracks().indexOf(file);
        if (row >= 0) playlistWindow->setCurrentTrackIndex(row);
        playTrack(file);
    }

    void playUrl(const QString &url) {
        if (retiring || url.isEmpty())
            return;
        const quint64 generation = ++playbackGeneration;
        resetTrackState();
        QUrl parsed = QUrl::fromUserInput(url.trimmed());
        if (parsed.isLocalFile()) {
            playFile(parsed.toLocalFile());
            return;
        }

        if (isPlaylistPath(parsed.path())) {
            resolvePlaylistUrl(parsed, 0, generation, std::make_shared<bool>(false));
            return;
        }

        if (parsed.scheme().compare("http", Qt::CaseInsensitive) == 0 ||
            parsed.scheme().compare("https", Qt::CaseInsensitive) == 0) {
            playHttpStream(parsed);
            return;
        }

        streamViaReplyActive = false;
        streamDirectFallbackTried = false;
        pendingStreamUrl = QUrl();
        cleanupNetworkStream();

        // icy/ftp (and any other non-http(s) remote scheme) still reach a network backend,
        // so apply the same SSRF host guard used for http(s) streams (WA-001).
        validateStreamHostAsync(parsed, [this, url, parsed, generation](bool allowed) {
            if (!playbackCallbackCurrent(generation))
                return;
            if (!allowed) {
                qWarning() << "Refusing to play stream: disallowed host" << parsed.host();
                return;
            }
            currentFile = url;
            routeVideoWindow(url);
            waSetSource(player, parsed);
            player->play();
            updateTrayTooltip();

            if (showSongNotifications && trayIcon) {
                QString title = metaTitle.isEmpty() ? url : metaTitle;
                trayIcon->showMessage("Winamp", title, QSystemTrayIcon::Information, 3000);
            }
        });
    }

public slots:
    void onPlayFile() {
        QString file = QFileDialog::getOpenFileName(this, "Open File", QString(),
            audioFileDialogFilter());
        if (!file.isEmpty()) {
            playFile(file);
            RecentFilesManager::instance().addFile(file);
        }
    }

    // Public accessors for main() CLI argument handling
    QMediaPlayer *getPlayer() { return player; }
    PlaylistWindow *getPlaylistWindow() { return playlistWindow; }

    QMediaPlayer::PlaybackState currentPlaybackState() const {
        if (chiptuneActive && chiptunePlayer)
            return chiptunePlayer->playbackState();
        return player ? player->playbackState() : QMediaPlayer::StoppedState;
    }

    void pausePlayback() {
        if (chiptuneActive && chiptunePlayer) {
            chiptunePlayer->pause();
            return;
        }
        if (player)
            player->pause();
    }

    // Seek bar thumb position: follows the mouse while dragging, else the player.
    // Length and position of the current cue range, or the whole file when
    // the row is not a cue track. seekDragPos is stored in that same range.
    qint64 trackLengthMs() const {
        if (chiptuneActive && chiptunePlayer)
            return qMax(qint64(0), chiptunePlayer->duration());
        if (!player)
            return 0;
        const qint64 fileEnd = activeCueEndMs >= 0 ? activeCueEndMs : player->duration();
        return qMax(qint64(0), fileEnd - activeCueStartMs);
    }
    bool cueEndReached(qint64 position) const {
        return activeCueEndMs >= 0 && position >= activeCueEndMs;
    }
    qint64 shownPosition() const {
        return seekDragPos >= 0 ? seekDragPos : trackPositionMs();
    }
    void seekTrackMs(qint64 position) {
        const qint64 len = trackLengthMs();
        if (len <= 0) return;
        cueAtEnd = false;
        const qint64 clamped = qBound(qint64(0), position, len);
        if (chiptuneActive && chiptunePlayer) {
            chiptunePlayer->seek(clamped);
            return;
        }
        if (!player) return;
        player->setPosition(activeCueStartMs + clamped);
    }
    qint64 trackPositionMs() const {
        if (chiptuneActive && chiptunePlayer)
            return qMax(qint64(0), chiptunePlayer->position());
        if (!player)
            return 0;
        qint64 rel = player->position() - activeCueStartMs;
        if (rel < 0)
            rel = 0;
        const qint64 len = trackLengthMs();
        if (len > 0 && rel > len)
            rel = len;
        return rel;
    }
    void commitSeekDrag() {
        if (seekDragPos >= 0) {
            if (chiptuneActive && chiptunePlayer)
                chiptunePlayer->seek(seekDragPos);
            else if (player)
                player->setPosition(activeCueStartMs + seekDragPos);
        }
        seekDragPos = -1;
    }
    // Classic posbar: 248px track, 29px thumb (219px travel); shade bar: 17px track at
    // x=226, 3px thumb (14px travel). Either way, grab the thumb by its centre.
    qint64 classicSeekPos(int x) const {
        const qint64 len = trackLengthMs();
        if (len <= 0)
            return 0;
        if (shadeMode) return (qint64)qBound(0, x - 227, 14) * len / 14;
        return (qint64)qBound(0, x - 16 - 14, 219) * len / 219;
    }

    // Balance slider: 38px track at x=177, 14px thumb (24px travel), grabbed by its centre.
    // Snaps to centre near the middle so it's easy to get back to 0, like Winamp.
    static int balanceFromX(int x) {
        int b = qBound(0, x - 177 - 7, 24) * 254 / 24 - 127;
        return qAbs(b) < 16 ? 0 : b;
    }
    // Text shown in the song-title area while dragging volume/balance (Winamp style).
    QString sliderReadout() const {
        if (isDraggingVolume) return QString("VOLUME: %1%").arg(volume * 100 / 255);
        if (isDraggingBalance) {
            QString text = balance == 0
                ? QStringLiteral("BALANCE: CENTER")
                : QString("BALANCE: %1% %2").arg(qAbs(balance) * 100 / 127).arg(balance < 0 ? "LEFT" : "RIGHT");
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
            text += QStringLiteral(" (NO TAP)");
#endif
            return text;
        }
        return QString();
    }

    void stopPlayback() {
        cancelFade();
        cancelCrossfade();
        ++playbackGeneration;
        if (playlistWindow) playlistWindow->cancelFolderAutoplay();
        cueSeekPending = false;
        if (chiptuneActive && chiptunePlayer) {
            chiptunePlayer->stop();
            return;
        }
        player->stop();
    }

    void applyCueSeek() {
        if (!cueSeekPending || !player->isSeekable() ||
            player->mediaStatus() == QMediaPlayer::LoadingMedia) return;
        cueSeekPending = false;
        player->setPosition(activeCueStartMs);
    }

    // Restart a stopped CUE row at its own offset, but leave paused playback in place.
    void playOrResume(bool promptIfEmpty = true) {
        cancelFade();
        if (playlistWindow) playlistWindow->cancelFolderAutoplay();
        if (currentFile.isEmpty()) {
            if (promptIfEmpty) openFile();
            else if (playlistWindow && playlistWindow->trackCount()) playlistWindow->playCurrentTrack();
        } else if (chiptuneActive && chiptunePlayer) {
            if (!chiptunePlayer->isLoaded())
                playTrack(currentFile);
            else
                chiptunePlayer->play();
        } else if (waSource(player).isEmpty()) playTrack(currentFile);
        else {
            if (cueAtEnd || player->playbackState() == QMediaPlayer::StoppedState) {
                cueSeekPending = activeCueStartMs > 0 || cueAtEnd;
                cueAtEnd = false;
                applyCueSeek();
            }
            player->play();
            applyCueSeek();
        }
    }

    // Repeat button, R key, and the modern repeat control share one cycle:
    // off → repeat all → repeat one → off. Toggling only repeatOn left
    // repeatTrack set, so the next click came back as repeat-one.
    void cycleRepeat() {
        if (!repeatOn) {
            repeatOn = true;
            repeatTrack = false;
        } else if (!repeatTrack) {
            repeatTrack = true;
        } else {
            repeatOn = false;
            repeatTrack = false;
        }
    }

    void noteEqualizerClosed() { eqBtnOn = false; update(); }
    void notePlaylistClosed() { plBtnOn = false; update(); }

    void toggleEasyMove() { easyMove = !easyMove; }
    bool easyMoveEnabled() const { return easyMove; }

    // True when a crossfade should begin at this playback position. Manual
    // next/previous never call this; they cancel an in-progress fade instead.
    bool crossfadeWouldStart(qint64 position, qint64 duration) const {
        if (!crossfadeOn || crossfadeSeconds <= 0 || crossfadeActive || retiring)
            return false;
        if (shuffleOn || (repeatOn && repeatTrack))
            return false;
        if (!nextPlayer || !waSource(nextPlayer).isValid() || duration <= 0)
            return false;
        const qint64 windowMs = qint64(crossfadeSeconds) * 1000;
        const qint64 remain = duration - position;
        return remain >= 0 && remain <= windowMs;
    }

    // Advance to the next track, honouring shuffle and repeat-all. Shared by the
    // Next button, B key, tray, MPRIS, plugins, TUI and end-of-track.
    void playNext() {
        cancelCrossfade();
        if (seekDiscChapter(1))
            return;
        if (retiring || !playlistWindow) return;
        int count = playlistWindow->trackCount();
        if (count == 0) return;
        const int queued = playlistWindow->queuedTrack(true);
        if (queued >= 0) {
            playlistWindow->setCurrentTrackIndex(queued);
            playTrack(playlistWindow->trackAt(queued));
            return;
        }
        int cur = playlistWindow->playingTrackIndex();
        if (cur < 0)
            cur = playlistWindow->currentTrackIndex();
        int next = cur + 1;
        if (shuffleOn && count > 1) {
            next = QRandomGenerator::global()->bounded(count - 1);  // any track but the current one
            if (next >= cur) next++;
        }
        if (next >= count) {
            if (!repeatOn) return;
            next = 0;
        }
        playlistWindow->setCurrentTrackIndex(next);
        playTrack(playlistWindow->trackAt(next));
    }

    // Mirror of playNext: shuffle picks another track, repeat wraps from the
    // first track to the last. Without repeat, Previous on the first track
    // stays put, the same way Next on the last track does.
    void playPrevious() {
        cancelCrossfade();
        if (seekDiscChapter(-1))
            return;
        if (retiring || !playlistWindow) return;
        int count = playlistWindow->trackCount();
        if (count == 0) return;
        int cur = playlistWindow->playingTrackIndex();
        if (cur < 0)
            cur = playlistWindow->currentTrackIndex();
        int prev;
        if (shuffleOn && count > 1) {
            if (cur < 0 || cur >= count) {
                prev = QRandomGenerator::global()->bounded(count);
            } else {
                prev = QRandomGenerator::global()->bounded(count - 1);
                if (prev >= cur) prev++;
            }
        } else {
            prev = cur - 1;
            if (prev < 0) {
                if (!repeatOn) return;
                prev = count - 1;
            }
        }
        playlistWindow->setCurrentTrackIndex(prev);
        playTrack(playlistWindow->trackAt(prev));
    }

    // Public accessors for Python plugin API
    void setPluginVolume(int v) { volume = qBound(0, v, 255); applyVolume(); update(); }
    int getPluginVolume() const { return volume; }
    QString getPluginCurrentFile() const { return currentFile; }

    // Read-only accessors for the headless TUI front-end (src/tui.*). These
    // expose live data produced by processAudioBuffer() (the audio callback,
    // which runs regardless of window visibility) plus the current display
    // title, so the terminal UI can render without the GUI being shown.
    // Distribute the same logarithmic bands as the GUI across the terminal.
    float tuiSpectrum(int column, int width) const {
        if (column < 0 || column >= width) return 0.f;
        return spectrumData[column * spectrumBands / width];
    }
    const float *tuiVuMeters() const { return vuData; }         // L/R RMS, 0.0-1.0
    QString tuiDisplayTitle() const {
        return metaTitle.isEmpty() ? QFileInfo(currentFile).completeBaseName() : metaTitle;
    }
    int tuiBitrateKbps() const { return mediaBitrate; }         // kbps
    int tuiSampleRateKHz() const { return mediaSampleRate; }    // kHz (e.g. 44)
    int tuiChannels() const { return mediaChannels; }           // 1=mono, 2=stereo

    void onPlayLocation() {
        PlayLocationDialog dialog(this);
        if (dialog.exec() == QDialog::Accepted) {
            QString url = dialog.getUrl();
            if (!url.isEmpty()) {
                playlistWindow->addTrack(url);
                int idx = playlistWindow->trackCount() - 1;
                if (idx >= 0) {
                    playlistWindow->setCurrentTrackIndex(idx);
                    playTrack(playlistWindow->trackAt(idx));
                }
            }
        }
    }

    void reattachVideoOutput() {
        if (!player || !videoWindow)
            return;
        const bool visible = videoWindow->isVisible();
        player->setVideoOutput(static_cast<QVideoWidget *>(nullptr));
        player->setVideoOutput(videoWindow->getVideoWidget());
        if (nextPlayer)
            nextPlayer->setVideoOutput(static_cast<QVideoWidget *>(nullptr));
        if (visible)
            videoWindow->show();
    }

    void onToggleAlwaysOnTop(bool checked) {
        alwaysOnTop = checked;
        waSetStayOnTop(this, checked);
        reattachVideoOutput();
        show();
    }
    
    // Classic window size: 275x116 (275x14 shaded), scaled 2x in double-size mode.
    void applyWindowSize() {
        if (isModernSkin) {
            setFixedSize(modernSkin.layout.size);
            return;
        }
        int k = doubleSize ? 2 : 1;
        setFixedSize(275 * k, (shadeMode ? 14 : 116) * k);
    }

    void onToggleDoubleSize() {
        doubleSize = !doubleSize;
        applyWindowSize();
        reflowDockedWindows();
        update();
    }
    
    void onToggleShadeMode() {
        shadeMode = !shadeMode;
        applyWindowSize();
        reflowDockedWindows();
        update();
    }

    void onShowAbout() {
        AboutDialog aboutDialog(WinampBitmaps::instance().basePath, this);
        aboutDialog.exec();
    }
    
    void onJumpToFile() {
        JumpToFileDialog dialog(playlistWindow->allTracks(), this);
        connect(&dialog, &JumpToFileDialog::queueTrack, this, [this](int row) {
            playlistWindow->queueTrack(row);
            cancelCrossfade();
        });
        if (dialog.exec() == QDialog::Accepted) {
            int idx = dialog.getSelectedIndex();
            if (idx >= 0 && idx < playlistWindow->trackCount()) {
                playlistWindow->setCurrentTrackIndex(idx);
                playTrack(playlistWindow->trackAt(idx));
            }
        }
    }
    
    void onAddBookmark() {
        if (!currentFile.isEmpty()) {
            QString title = metaTitle.isEmpty() ? QFileInfo(currentFile).baseName() : metaTitle;
            BookmarkManager::instance().addBookmark(title, currentFile);
        }
    }

    void onSkinChanged(const QString &skinPath) {
        QString source = skinPath;
        QString loadPath = skinPath;
        if (isSkinArchivePath(skinPath)) {
            if (!QFile::exists(skinPath))
                return;
            loadPath = extractSkinArchive(skinPath);
            if (loadPath.isEmpty())
                return;
        } else if (skinPath.isEmpty() || !QDir(skinPath).exists()) {
            return;
        }

        if (isModernSkinDir(loadPath) || skinPath.endsWith(".wal", Qt::CaseInsensitive)) {
            ModernSkinEngine candidate;
            if (!candidate.loadSkin(loadPath)) {
                qWarning() << "Unsupported modern skin:" << source;
                if (isVisible())
                    QMessageBox::warning(this, "Modern Skin", "No usable main layout with a Play button was found. Keeping the current skin.");
                return;
            }
            modernSkin = std::move(candidate);
            inlineAvs.setEnabled(modernSkin.layout.hasAvs);
            inlineFirst = 0;
            inlinePlaying = -1;
            isModernSkin = true;
            playlistWindow->setPlaylistSkin(&modernSkin);
            refreshModernLayout();
        } else {
            isModernSkin = false;
            inlineAvs.setEnabled(false);
            playlistWindow->setPlaylistSkin(nullptr);
            modernSkin = ModernSkinEngine();
            clearMask();
            syncStandalonePanels();
            WinampBitmaps::instance().loadAll(loadPath);
            g_plColors = parsePleditTxt(loadPath);
            
            QString appDir = QCoreApplication::applicationDirPath();
            QStringList fallbacks = winampSkinAndResourcePaths(appDir);
            for (const QString &fb : fallbacks) {
                QDir d(fb);
                if (d.exists())
                    WinampBitmaps::instance().loadMissing(d.absolutePath());
            }
            
            // Restore classic fixed size
            applyWindowSize();
        }
        
        // Force all windows to repaint
        update();
        playlistWindow->applyPlaylistColors();
        playlistWindow->update();
        modernPressed = modernHovered = -1;
        seekDragPos = -1;
        reflowDockedWindows();
        eqWindow->update();
        if (videoWindow)
            videoWindow->update();
        if (mediaLibraryWindow)
            mediaLibraryWindow->setSkinPath(isModernSkin ? QString() : loadPath);

        QSettings s(configPath(), QSettings::IniFormat);
        activeSkinPath = source;
        s.setValue("skin", source);
    }

    void setActiveSkinPath(const QString &path) { activeSkinPath = path; }

public:
    void refreshModernLayout();
    void syncStandalonePanels();
    void togglePanel(bool eq);
    void paintInlinePlaylist(QPainter &p, QRect r);
    void wheelEvent(QWheelEvent *event) override;
    void paintModern(QPainter &p);
    bool modernVisible(const SkinControl &c) const;
    int modernHit(QPoint pos) const;
    void modernSlide(const SkinControl &c, QPoint pos);
    void modernAction(SkinControl c, QPoint pos);

    void updateMetersFloat(const float *interleaved, int channels, int sampleCount) {
        const int n = qMin(sampleCount, 512);
        if (!interleaved || n <= 0 || channels <= 0)
            return;
        float fftInput[512] = {};
        float lSum = 0.0f, rSum = 0.0f;
        for (int i = 0; i < n; ++i) {
            const float l = interleaved[i * channels];
            const float r = channels > 1 ? interleaved[i * channels + 1] : l;
            fftInput[i] = l;
            if (i < 75)
                oscData[i] = l;
            lSum += l * l;
            rSum += r * r;
        }
        vuData[0] = sqrtf(lSum / n) * 3.0f;
        vuData[1] = sqrtf(rSum / n) * 3.0f;

        float magnitudes[256];
        fft512(fftInput, magnitudes);

        static const int sa_bins[spectrumBands + 1] = {
            1, 2, 3, 4, 6, 8, 11, 15, 21, 29,
            40, 54, 74, 101, 137, 187, 208, 230, 245, 256
        };
        for (int i = 0; i < spectrumBands; ++i) {
            float maxVal = 0.0f;
            for (int j = sa_bins[i]; j < sa_bins[i + 1]; ++j)
                if (magnitudes[j] > maxVal)
                    maxVal = magnitudes[j];
            float db = 0.0f;
            if (maxVal > 0.001f)
                db = log10f(1.0f + maxVal * 5.0f) / log10f(1.0f + 5.0f * 50.0f);
            spectrumData[i] = qBound(0.0f, db, 1.0f);
        }
        if (milkdropWindow && milkdropWindow->isVisible())
            milkdropWindow->feedPCMFloat(interleaved, sampleCount, channels);
    }

    void processChiptunePcm(float *samples, int frames, int sampleRate) {
        if (!samples || frames <= 0 || sampleRate <= 0)
            return;
        constexpr int ch = Chiptune::kChannels;
        if (chiptunePlayer && chiptunePlayer->playbackState() == QMediaPlayer::PlayingState)
            updateMetersFloat(samples, ch, frames);

        const bool eqOn = eqWindow && eqWindow->isEnabled();
        if (eqOn) {
            if (!chiptuneEqReady || chiptuneEqSampleRate != sampleRate) {
                eq10_setup(chiptuneEqState, ch, static_cast<double>(sampleRate));
                chiptuneEqSampleRate = sampleRate;
                chiptuneEqReady = true;
            }
            const int totalSamples = frames * ch;
            if (eqDspOutBuf.size() < totalSamples)
                eqDspOutBuf.resize(totalSamples);
            const float preampGain = eq_preamp_table[qBound(0, 63 - eqWindow->getPreampValue(), 63)];
            for (int i = 0; i < totalSamples; ++i)
                samples[i] *= preampGain;
            for (int b = 0; b < 10; ++b)
                eq10_setgain(chiptuneEqState, ch, b, eq10_valtodb(eqWindow->getBandValue(b)));
            for (int c = 0; c < ch; ++c)
                eq10_processf(&chiptuneEqState[c], samples, eqDspOutBuf.data(), frames, c, ch);
            memcpy(samples, eqDspOutBuf.constData(), static_cast<size_t>(totalSamples) * sizeof(float));
        } else {
            chiptuneEqReady = false;
        }

        const PlaybackOutputGain gain = playbackOutputGain(volume, balance);
        const float fade = crossfadeOutGain;
        for (int i = 0; i < frames; ++i) {
            samples[i * 2 + 0] *= gain.left * fade;
            samples[i * 2 + 1] *= gain.right * fade;
        }
    }

    void onChiptuneTrackFinished() {
        if (retiring || !chiptuneActive)
            return;
        if (stopAfterCurrent) {
            stopAfterCurrent = false;
            stopPlayback();
            update();
            return;
        }
        if (repeatOn && repeatTrack && chiptunePlayer) {
            chiptunePlayer->seek(0);
            chiptunePlayer->play();
            return;
        }
        playNext();
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    void updateMeters(const QAudioBuffer &buffer, int channels, int sampleCount) {
        const QAudioFormat fmt = buffer.format();
        if (inlineAvs.enabled() && modernSkin.layout.hasAvs && isVisible())
            inlineAvs.feed(buffer);

        // ---- VISUALIZATION (always runs, regardless of EQ) ----
        auto extractData = [&](const auto *data, float center, float scale) {
            const int n = qMin(sampleCount, 512);
            if (n <= 0 || channels <= 0) return;
            float fftInput[512] = {};
            float lSum = 0, rSum = 0;
            for (int i = 0; i < n; ++i) {
                const float l = (float(data[i * channels]) - center) * scale;
                const float r = channels > 1 ? (float(data[i * channels + 1]) - center) * scale : l;
                fftInput[i] = l;
                if (i < 75) oscData[i] = l;
                lSum += l * l;
                rSum += r * r;
            }
            vuData[0] = sqrtf(lSum / n) * 3.0f;
            vuData[1] = sqrtf(rSum / n) * 3.0f;

            float magnitudes[256];
            fft512(fftInput, magnitudes);

            // Logarithmic bin mapping (octave-based, matching Winamp's original sa_tab[])
            // Maps 256 FFT bins into 19 display bars with log-frequency grouping
            static const int sa_bins[spectrumBands + 1] = {
                1, 2, 3, 4, 6, 8, 11, 15, 21, 29,
                40, 54, 74, 101, 137, 187, 208, 230, 245, 256
            };
            for (int i = 0; i < spectrumBands; i++) {
                int startBin = sa_bins[i];
                int endBin = sa_bins[i + 1];
                float maxVal = 0;
                for (int j = startBin; j < endBin; j++)
                    if (magnitudes[j] > maxVal) maxVal = magnitudes[j];
                float db = 0;
                if (maxVal > 0.001f) {
                    db = log10f(1.0f + maxVal * 5.0f) / log10f(1.0f + 5.0f * 50.0f);
                }
                spectrumData[i] = qBound(0.0f, db, 1.0f);
            }
        };

        switch (fmt.sampleFormat()) {
        case QAudioFormat::UInt8: extractData(buffer.constData<quint8>(), 128.f, 1.f / 128); break;
        case QAudioFormat::Int16: extractData(buffer.constData<qint16>(), 0.f, 1.f / 32768); break;
        case QAudioFormat::Int32: extractData(buffer.constData<qint32>(), 0.f, 1.f / 2147483648.f); break;
        case QAudioFormat::Float: extractData(buffer.constData<float>(), 0.f, 1.f); break;
        default: return;
        }
        if (milkdropWindow && milkdropWindow->isVisible()) {
            if (fmt.sampleFormat() == QAudioFormat::Int16)
                milkdropWindow->feedPCMInt16(buffer.constData<qint16>(), sampleCount, channels);
            else if (fmt.sampleFormat() == QAudioFormat::Float)
                milkdropWindow->feedPCMFloat(buffer.constData<float>(), sampleCount, channels);
        }
    }

    void processAudioBuffer(const QAudioBuffer &buffer) {
        const QAudioFormat fmt = buffer.format();
        int channels = fmt.channelCount();
        int sampleCount = buffer.frameCount();
        if (channels > 0)
            sampleCount = qMin(sampleCount, buffer.sampleCount() / channels);

        if (sampleCount <= 0 || channels <= 0) {
            if (eqDspActive && !fmt.isValid()) releaseDspOutput();
            return;
        }
        // Update media info from audio format
        mediaChannels = channels;
        int sr = fmt.sampleRate();
        if (sr > 0) mediaSampleRate = sr / 1000; // e.g. 44100 -> 44

        // A queued buffer can arrive after Pause or Stop cleared the display.
        if (player->playbackState() == QMediaPlayer::PlayingState)
            updateMeters(buffer, channels, sampleCount);

        // ---- Output processing (EQ and/or balance) ----
        // QAudioOutput has no pan control. Whenever the equalizer is on, or
        // balance is off-center, mute the direct device and write the shaped
        // samples through QAudioSink. Centered balance with EQ off stays on
        // the direct device.
        const bool eqOn = eqWindow && eqWindow->isEnabled();
        if (playbackDspNeeded(eqOn, balance) && fmt.isValid() && fmt.bytesPerSample() > 0) {
            const int sampleRate = fmt.sampleRate();

            // Network streams can deliver buffers before the container format is
            // resolved (sampleRate/channels == 0). Skip those without muting the
            // direct output or touching the sink state, otherwise the direct path
            // gets muted here while the QAudioSink below never gets created.
            if (sampleRate <= 0 || channels <= 0)
                return;

            // Input stride can be wider than the mono/stereo output. Compare
            // sink formats, or every surround buffer restarts the device.
            const int outputChannels = qMin(channels, 2);
            if (sampleRate != eqSampleRate || outputChannels != eqChannels) {
                eqSampleRate = sampleRate;
                eqChannels = outputChannels;
                eqFiltersReady = false;

                if (audioSink) {
                    audioSink->stop();
                    delete audioSink;
                }
                eqSinkPending.clear();
                QAudioFormat outFmt;
                outFmt.setChannelCount(eqChannels);
                outFmt.setSampleRate(sampleRate);
                outFmt.setSampleFormat(QAudioFormat::Float);
                audioSink = new QAudioSink(QMediaDevices::defaultAudioOutput(), outFmt, this);
                audioSink->setBufferSize(sampleRate * eqChannels * sizeof(float) / 5);
                audioSinkDevice = audioSink->start();
            }

            if (!audioSinkDevice || audioSink->state() == QAudio::StoppedState) {
                releaseDspOutput();
                return;
            }

            if (eqOn && !eqFiltersReady) {
                eq10_setup(eqState, eqChannels, static_cast<double>(sampleRate));
                eqFiltersReady = true;
            }
            if (!eqOn)
                eqFiltersReady = false;

            const int totalSamples = sampleCount * eqChannels;
            if (eqDspFloatBuf.size() < totalSamples) {
                eqDspFloatBuf.resize(totalSamples);
                eqDspOutBuf.resize(totalSamples);
            }

            const float preampGain = eqOn
                ? eq_preamp_table[qBound(0, 63 - eqWindow->getPreampValue(), 63)]
                : 1.0f;

            // Integer PCM uses a power-of-two scale. UInt8 silence is 128.
            auto convert = [&](const auto *src, float center, float scale) {
                const float factor = preampGain * scale;
                for (int i = 0; i < sampleCount; ++i)
                    for (int ch = 0; ch < eqChannels; ++ch)
                        eqDspFloatBuf[i * eqChannels + ch] =
                            (float(src[i * channels + ch]) - center) * factor;
            };
            switch (fmt.sampleFormat()) {
            case QAudioFormat::UInt8: convert(buffer.constData<quint8>(), 128.f, 1.f / 128); break;
            case QAudioFormat::Int16: convert(buffer.constData<qint16>(), 0.f, 1.f / 32768); break;
            case QAudioFormat::Int32: convert(buffer.constData<qint32>(), 0.f, 1.f / 2147483648.f); break;
            case QAudioFormat::Float: convert(buffer.constData<float>(), 0.f, 1.f); break;
            default: releaseDspOutput(); return;
            }

            if (eqOn) {
                for (int b = 0; b < 10; b++)
                    eq10_setgain(eqState, eqChannels, b, eq10_valtodb(eqWindow->getBandValue(b)));
                for (int ch = 0; ch < eqChannels; ch++) {
                    eq10_processf(&eqState[ch], eqDspFloatBuf.data(), eqDspOutBuf.data(),
                                  sampleCount, ch, eqChannels);
                }
            } else {
                memcpy(eqDspOutBuf.data(), eqDspFloatBuf.constData(),
                       static_cast<size_t>(totalSamples) * sizeof(float));
            }

            const PlaybackOutputGain gain = playbackOutputGain(volume, balance);
            const float mono = static_cast<float>(volume) / 255.0f;
            for (int i = 0; i < sampleCount; i++) {
                const float fade = crossfadeOutGain;
                if (eqChannels >= 2) {
                    eqDspOutBuf[i * eqChannels + 0] *= gain.left * fade;
                    eqDspOutBuf[i * eqChannels + 1] *= gain.right * fade;
                } else {
                    eqDspOutBuf[i * eqChannels + 0] *= mono * fade;
                }
            }

            const auto *out = reinterpret_cast<const char *>(eqDspOutBuf.constData());
            bool failed = false;
            writeOrderedPcm(eqSinkPending, out, totalSamples * sizeof(float),
                            [&](const char *ptr, qint64 len) {
                const auto n = audioSinkDevice->write(ptr, len);
                failed = n < 0;
                return n;
            });
            if (failed || audioSink->state() == QAudio::StoppedState) {
                releaseDspOutput();
            } else if (!eqDspActive) {
                waSetOutputVolume(player, audioOutput, 0.0f);
                eqDspActive = true;
            }
        } else if (eqDspActive) {
            releaseDspOutput();
        }
    }

    void releaseDspOutput() {
        eqDspActive = eqFiltersReady = false;
        waSetOutputVolume(player, audioOutput, volume / 255.0f * crossfadeOutGain);
        if (audioSink) {
            audioSink->stop();
            delete audioSink;
            audioSink = nullptr;
            audioSinkDevice = nullptr;
        }
        eqSinkPending.clear();
        eqSampleRate = eqChannels = 0;
    }
#endif

    void cleanupNetworkStream() {
        if (streamReply) {
            streamReply->abort();
            streamReply->deleteLater();
            streamReply = nullptr;
        }
    }

    void fallbackToDirectStream() {
        if (retiring || !player || !streamViaReplyActive || streamDirectFallbackTried || !pendingStreamUrl.isValid()) return;
        streamDirectFallbackTried = true;
        streamViaReplyActive = false;

        cleanupNetworkStream();
        currentFile = pendingStreamUrl.toString();
        waSetSource(player, pendingStreamUrl);
        player->play();
        updateTrayTooltip();

        if (showSongNotifications && trayIcon) {
            QString title = metaTitle.isEmpty() ? pendingStreamUrl.toString() : metaTitle;
            trayIcon->showMessage("Winamp", title, QSystemTrayIcon::Information, 3000);
        }
    }

    // Blocks SSRF: rejects loopback / RFC1918 / link-local (incl. 169.254.169.254) / multicast /
    // unspecified targets so a malicious playlist or redirecting stream can't reach internal
    // services. Deliberately does NOT use QHostAddress::isGlobal()/isSiteLocal() - on Qt6 those
    // do not treat 10/8, 172.16/12, or 192.168/16 as non-global, which would leave the RFC1918
    // case (the report's own `http://192.168.1.1/reboot` example) unguarded. toIPv4Address()
    // also normalizes IPv4-mapped IPv6 literals (::ffff:10.0.0.1) onto the same range checks.
    static bool isDisallowedStreamAddress(const QHostAddress &addr) {
        if (addr.isNull() || addr.isLoopback() || addr.isLinkLocal() ||
            addr.isMulticast() || addr.isBroadcast() || addr.isUniqueLocalUnicast()) {
            return true;
        }
        bool isV4 = false;
        quint32 v4 = addr.toIPv4Address(&isV4);
        if (isV4) {
            if (v4 == 0) return true;                            // 0.0.0.0 (unspecified)
            if ((v4 & 0xFF000000u) == 0x0A000000u) return true;   // 10.0.0.0/8
            if ((v4 & 0xFFF00000u) == 0xAC100000u) return true;   // 172.16.0.0/12
            if ((v4 & 0xFFFF0000u) == 0xC0A80000u) return true;   // 192.168.0.0/16
        }
        return false;
    }

    // Resolves url's host (or parses it directly if it's already an IP literal) and reports via
    // onResult(true) only if every candidate address is publicly routable. Runs async so a slow
    // or malicious DNS server can't block the UI thread.
    void validateStreamHostAsync(const QUrl &url, std::function<void(bool)> onResult) {
        QHostAddress literal(url.host());
        if (!literal.isNull()) {
            onResult(!isDisallowedStreamAddress(literal));
            return;
        }
        QHostInfo::lookupHost(url.host(), this, [onResult](const QHostInfo &info) {
            if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
                onResult(false);
                return;
            }
            for (const QHostAddress &addr : info.addresses()) {
                if (isDisallowedStreamAddress(addr)) {
                    onResult(false);
                    return;
                }
            }
            onResult(true);
        });
    }

    // Playlist references (.pls/.m3u/.m3u8) can themselves redirect to another playlist
    // (e.g. an SSL variant), so cap the hop count rather than following indefinitely.
    static constexpr int kMaxPlaylistResolveDepth = 3;

    // Fetches a remote M3U/PLS playlist and enqueues every entry. Without this, the
    // playlist's raw text gets handed straight to FFmpeg, which can misdetect it as
    // some other container and "play" it with no audio stream at all.
    bool playbackCallbackCurrent(quint64 generation) const {
        return generation == playbackGeneration;
    }

    // `started` is shared across nested playlist hops so only the first real
    // media entry begins playback. playTrack() bumps playbackGeneration; nested
    // fetches keep using the generation from after that bump.
    void enqueuePlaylistEntries(const QStringList &entries, int depth, quint64 generation,
                                const std::shared_ptr<bool> &started, const QStringList &tags = {}) {
        if (!playlistWindow || !started || !playbackCallbackCurrent(generation))
            return;
        QStringList nested;
        int firstAdded = -1;
        for (int i = 0; i < entries.size(); ++i) {
            const QString &entry = entries[i];
            if (!playbackCallbackCurrent(generation))
                return;
            if (isPlaylistPath(entry)) {
                nested.append(entry);
                continue;
            }
            const int before = playlistWindow->trackCount();
            playlistWindow->addTrack(entry, tags.value(i));
            if (firstAdded < 0 && playlistWindow->trackCount() > before)
                firstAdded = before;
        }
        if (!*started && firstAdded >= 0 && playbackCallbackCurrent(generation)) {
            *started = true;
            playlistWindow->setCurrentTrackIndex(firstAdded);
            playTrack(playlistWindow->trackAt(firstAdded));
        }
        if (depth + 1 >= kMaxPlaylistResolveDepth)
            return;
        const quint64 follow = playbackGeneration;
        for (const QString &entry : nested) {
            const QUrl entryUrl = QUrl::fromUserInput(entry);
            const QString local = entryUrl.isLocalFile() ? entryUrl.toLocalFile() : entry;
            if (entryUrl.isLocalFile() || (!isRemoteMediaLocation(entry) && QFile::exists(local)))
                resolveLocalPlaylistFile(local, depth + 1, follow, started);
            else
                resolvePlaylistUrl(entryUrl, depth + 1, follow, started);
        }
    }

    void resolvePlaylistUrl(const QUrl &url, int depth, quint64 generation,
                            const std::shared_ptr<bool> &started) {
        if (depth >= kMaxPlaylistResolveDepth) {
            qWarning() << "Playlist resolution exceeded max depth, giving up:" << url;
            return;
        }
        if (!playbackCallbackCurrent(generation))
            return;
        validateStreamHostAsync(url, [this, url, depth, generation, started](bool allowed) {
            if (!playbackCallbackCurrent(generation))
                return;
            if (!allowed) {
                qWarning() << "Refusing to fetch playlist: disallowed host" << url.host();
                return;
            }
            if (!networkManager) {
                networkManager = new QNetworkAccessManager(this);
            }
            QNetworkRequest request(url);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
            request.setMaximumRedirectsAllowed(5);
            request.setTransferTimeout(15000);
#else
            request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
#endif
            request.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64; rv:126.0) Gecko/20100101 Firefox/126.0");

            QNetworkReply *reply = networkManager->get(request);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
            connect(reply, &QNetworkReply::redirected, this, [this, reply, generation](const QUrl &redirectUrl) {
                validateStreamHostAsync(redirectUrl, [this, reply, redirectUrl, generation](bool allowed) {
                    if (!playbackCallbackCurrent(generation))
                        return;
                    if (allowed) reply->redirectAllowed();
                    else {
                        qWarning() << "Refusing to follow playlist redirect: disallowed host" << redirectUrl.host();
                        reply->abort();
                    }
                });
            });
#endif
            connect(reply, &QNetworkReply::finished, this, [this, reply, url, depth, generation, started]() {
                reply->deleteLater();
                if (!playbackCallbackCurrent(generation))
                    return;
                if (reply->error() != QNetworkReply::NoError) {
                    qWarning() << "Failed to fetch playlist:" << reply->errorString();
                    return;
                }
                const QStringList entries = playlistEntries(reply->readAll(), url);
                if (entries.isEmpty()) {
                    qWarning() << "No playable entries found in playlist" << url;
                    return;
                }
                enqueuePlaylistEntries(entries, depth, generation, started);
            });
        });
    }

    // Local-file counterpart of resolvePlaylistUrl() — same reasoning, no network fetch needed.
    void resolveLocalPlaylistFile(const QString &path, int depth, quint64 generation,
                                  const std::shared_ptr<bool> &started) {
        if (!playbackCallbackCurrent(generation))
            return;
        if (depth >= kMaxPlaylistResolveDepth) {
            qWarning() << "Playlist resolution exceeded max depth, giving up:" << path;
            return;
        }
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) return;
        const QByteArray data = f.readAll();
        f.close();
        if (!playbackCallbackCurrent(generation))
            return;
        const QUrl base = QUrl::fromLocalFile(QFileInfo(path).absolutePath() + QLatin1Char('/'));
        QStringList tags;
        const QStringList entries = playlistEntries(data, base, &tags);
        if (entries.isEmpty()) {
            qWarning() << "No playable entries found in playlist" << path;
            return;
        }
        enqueuePlaylistEntries(entries, depth, generation, started, tags);
    }

    void playHttpStream(const QUrl &url) {
        const quint64 generation = ++playbackGeneration;
        pendingStreamUrl = url;
        streamViaReplyActive = true;
        streamDirectFallbackTried = false;
        cleanupNetworkStream();

        validateStreamHostAsync(url, [this, url, generation](bool allowed) {
            if (!playbackCallbackCurrent(generation))
                return;
            if (!allowed) {
                qWarning() << "Refusing to stream: disallowed host" << url.host();
                streamViaReplyActive = false;
                return;
            }
            startHttpStreamRequest(url, generation);
        });
    }

    void startHttpStreamRequest(const QUrl &url, quint64 generation) {
        if (retiring || !player || !playbackCallbackCurrent(generation))
            return;
        if (!networkManager) {
            networkManager = new QNetworkAccessManager(this);
        }

        QNetworkRequest request(url);
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        // UserVerifiedRedirectPolicy holds each redirect until validateStreamHostAsync()
        // clears it (see the redirected() handler below), so cross-origin hops can't bypass
        // the SSRF guard the way NoLessSafeRedirectPolicy would allow.
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
#else
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(5, 9, 0)
        request.setMaximumRedirectsAllowed(5);
#endif
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        request.setTransferTimeout(15000);
#endif
        request.setRawHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64; rv:126.0) Gecko/20100101 Firefox/126.0");
        request.setRawHeader("Accept", "*/*");
        request.setRawHeader("Accept-Language", "en-US,en;q=0.9");
        request.setRawHeader("Cache-Control", "no-cache");
        request.setRawHeader("Pragma", "no-cache");
        QString origin = url.scheme() + "://" + url.host();
        request.setRawHeader("Referer", origin.toUtf8());
        request.setRawHeader("Origin", origin.toUtf8());

        streamReply = networkManager->get(request);
        connect(streamReply, &QNetworkReply::finished, this, [this, generation]() {
            if (!playbackCallbackCurrent(generation)) return;
            if (!streamViaReplyActive || !streamReply) return;
            if (streamReply->error() != QNetworkReply::NoError) {
                fallbackToDirectStream();
            }
        });
#if QT_VERSION >= QT_VERSION_CHECK(5, 15, 0)
        connect(streamReply, &QNetworkReply::redirected, this, [this, generation](const QUrl &redirectUrl) {
            QNetworkReply *reply = streamReply;
            if (!reply) return;
            validateStreamHostAsync(redirectUrl, [this, reply, redirectUrl, generation](bool allowed) {
                if (!playbackCallbackCurrent(generation)) return;
                if (streamReply != reply) return; // stream already replaced/aborted
                if (allowed) {
                    reply->redirectAllowed();
                } else {
                    qWarning() << "Refusing to follow redirect: disallowed host" << redirectUrl.host();
                    reply->abort();
                }
            });
        });
#endif
        waSetNetworkStream(player, streamReply, url);
        currentFile = url.toString();
        routeVideoWindow(currentFile);
        player->play();
        updateTrayTooltip();

        if (showSongNotifications && trayIcon) {
            QString title = metaTitle.isEmpty() ? url.toString() : metaTitle;
            trayIcon->showMessage("Winamp", title, QSystemTrayIcon::Information, 3000);
        }
    }

protected:
    void changeEvent(QEvent *event) override {
        if (event->type() == QEvent::WindowStateChange) {
            if (windowState() & Qt::WindowMinimized) {
                // Minimizing: remember which child windows are visible, then hide them
                wasPlaylistVisible = (playlistWindow && playlistWindow->isVisible());
                wasEqVisible = (eqWindow && eqWindow->isVisible());
                wasVideoVisible = (videoWindow && videoWindow->isVisible());
                wasMilkdropVisible = (milkdropWindow && milkdropWindow->isVisible());
                wasMediaLibVisible = (mediaLibraryWindow && mediaLibraryWindow->isVisible());
                if (playlistWindow) playlistWindow->hide();
                if (eqWindow) eqWindow->hide();
                if (videoWindow) videoWindow->hide();
                if (milkdropWindow) milkdropWindow->hide();
                if (mediaLibraryWindow) mediaLibraryWindow->hide();
                if (minimizeToTray && trayIcon) {
                    // Fully hide (removing the taskbar entry) instead of leaving a native
                    // minimized window; the tray icon's click handler restores it.
                    QTimer::singleShot(0, this, [this]() { hide(); });
                }
            } else if (!(windowState() & Qt::WindowMinimized)) {
                // Restoring: show only the windows that were visible before
                if (wasPlaylistVisible && playlistWindow && !modernSkin.layout.hasPlaylist) playlistWindow->show();
                if (wasEqVisible && eqWindow && !modernSkin.layout.hasEq) eqWindow->show();
                if (wasVideoVisible && videoWindow) videoWindow->show();
                if (wasMilkdropVisible && milkdropWindow) milkdropWindow->show();
                if (wasMediaLibVisible && mediaLibraryWindow) mediaLibraryWindow->show();
            }
        }
        QWidget::changeEvent(event);
    }

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, false);

        // ---- Modern skin mode: use XML-based renderer ----
        if (isModernSkin) {
            paintModern(p);
            return;
        }

        auto &bmp = WinampBitmaps::instance();

        // ---- Double-size: scale everything 2x ----
        if (doubleSize) {
            p.scale(2.0, 2.0);
        }

        // ---- Shade mode: compact 275x14 titlebar-only view ----
        if (shadeMode) {
            // Draw shade background from titlebar.bmp (shade bar)
            if (!bmp.titlebar.isNull()) {
                // Shade titlebar: active at line 29, inactive at line 42, each 275x14
                int shadeY = isActiveWindow() ? 29 : 42;
                p.drawPixmap(0, 0, bmp.titlebar, 27, shadeY, 275, 14);
            } else {
                p.fillRect(0, 0, 275, 14, QColor(66, 66, 99));
            }
            drawShadeInfo(p);
            return;
        }

        // Main background
        if (!bmp.main.isNull())
            p.drawPixmap(0, 0, bmp.main);
        else {
            p.fillRect(rect(), QColor(66, 66, 99));
            p.setPen(QColor(0, 255, 0));
            p.setFont(QFont("Tahoma", 7, QFont::Bold));
            p.drawText(10, 14, QString::fromUtf8(kWinampWindowTitle));
            return;
        }

        // Titlebar: starts at x=27 in titlebar.bmp, active at y=0, inactive at y=15, 275x14
        if (!bmp.titlebar.isNull()) {
            int tbY = isActiveWindow() ? 0 : 15;
            p.drawPixmap(0, 0, bmp.titlebar, 27, tbY, 275, 14);
        }

        // Clutterbar — left side options bar (O/A/I/D/V buttons) at (10,22)
        // Matching Windows draw.cpp draw_clutterbar() function
        drawClutterbar(p);

        // Play/pause status indicator. playpaus.bmp: play 0, pause 9, stop 18 (9x9 each),
        // then 3px status lights: 36 = green (playing), 39 = red (buffering).
        // Playing draws the light at (24,28) and the arrow (minus its first column) at 27.
        if (!bmp.playpaus.isNull()) {
            auto state = currentPlaybackState();
            if (state == QMediaPlayer::PlayingState) {
                auto ms = chiptuneActive ? QMediaPlayer::BufferedMedia : player->mediaStatus();
                bool buffering = !chiptuneActive && (ms == QMediaPlayer::LoadingMedia || ms == QMediaPlayer::BufferingMedia
                              || ms == QMediaPlayer::StalledMedia);
                p.drawPixmap(24, 28, bmp.playpaus, buffering ? 39 : 36, 0, 3, 9);
                p.drawPixmap(27, 28, bmp.playpaus, 1, 0, 8, 9);
            } else {
                p.drawPixmap(26, 28, bmp.playpaus, state == QMediaPlayer::PausedState ? 9 : 18, 0, 9, 9);
            }
        }

        // Time display — digits are 9x13 in numbers.bmp
        // Positions: mins_tens(48,26), mins_ones(60,26), secs_tens(78,26), secs_ones(90,26),
        // minus sign at 36. The colon is baked into MAIN.BMP (x=72); neither numbers.bmp
        // nor nums_ex.bmp (digits, blank, minus) has a colon glyph.
        // Click the time area to toggle elapsed / remaining
        
        // Prefer nums_ex.bmp if available (extended numbers with animated colon)
        const QPixmap &numberBitmap = !bmp.numbers_ex.isNull() ? bmp.numbers_ex : bmp.numbers;
        
        if (!numberBitmap.isNull()) {
            qint64 displayMs;
            if (showRemainingTime && trackLengthMs() > 0) {
                displayMs = trackLengthMs() - shownPosition();
                // Minus: nums_ex.bmp's 12th glyph, else the middle bar of numbers.bmp's "2"
                if (numberBitmap.width() >= 108)
                    p.drawPixmap(36, 26, numberBitmap, 99, 0, 9, 13);
                else
                    p.drawPixmap(38, 32, numberBitmap, 20, 6, 5, 1);
            } else {
                displayMs = shownPosition();
            }
            int sec = displayMs / 1000;
            int mins = sec / 60;
            sec %= 60;
            auto drawDigit = [&](int dx, int d) {
                int srcX = (d >= 0 && d <= 9) ? d * 9 : 90; // 90 = blank
                p.drawPixmap(dx, 26, numberBitmap, srcX, 0, 9, 13);
            };

            drawDigit(48, (mins / 10) % 10);
            drawDigit(60, mins % 10);
            drawDigit(78, sec / 10);
            drawDigit(90, sec % 10);
        }

        // Scrolling song title in text area (111,27) ~154x6
        // Uses metadata (Artist - Title) when available, falls back to filename
        QString readout = sliderReadout();
        if (!bmp.text.isNull() && !readout.isEmpty()) {
            int textX = 111;
            for (QChar ch : readout) {
                QPoint cp = ::getTextCharPos(ch);
                if (cp.x() >= 0)
                    p.drawPixmap(textX, 27, bmp.text, cp.x(), cp.y(), 5, 6);
                textX += 5;
            }
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
        } else if (!bmp.text.isNull() && visMode != 0) {
            // Spectrum / oscilloscope / VU read the audio tap, which this Qt lacks.
            const QString notice = QStringLiteral("NO AUDIO TAP");
            int textX = 111;
            for (QChar ch : notice) {
                QPoint cp = ::getTextCharPos(ch);
                if (cp.x() >= 0)
                    p.drawPixmap(textX, 27, bmp.text, cp.x(), cp.y(), 5, 6);
                textX += 5;
            }
#endif
        } else if (!bmp.text.isNull() && !currentFile.isEmpty()) {
            const QString rawTitle = metaTitle.isEmpty()
                ? QFileInfo(currentFile).completeBaseName()
                : metaTitle;
            // text.bmp is a Latin bitmap font. ASCII titles stay on that font.
            // A title with any missing glyph is drawn with a system font instead
            // so Cyrillic and other letters are not dropped.
            const bool useBitmap = bitmapFontCanRender(rawTitle.toUpper());
            const QString title = useBitmap ? rawTitle.toUpper() : rawTitle;
            const QString gap = QStringLiteral("  ***  ");
            const QString scrollText = title + gap + title;

            p.save();
            p.setClipRect(111, 27, 154, 6);
            if (useBitmap) {
                const int charW = 5;
                int totalW = (title.length() + gap.length()) * charW;
                if (totalW < 1) totalW = 1;
                int textX = 111 - (scrollOffset % totalW);
                for (const QChar &ch : scrollText) {
                    const QPoint cp = ::getTextCharPos(ch);
                    if (cp.x() >= 0)
                        p.drawPixmap(textX, 27, bmp.text, cp.x(), cp.y(), 5, 6);
                    textX += charW;
                }
            } else {
                QFont font(QStringLiteral("DejaVu Sans"));
                font.setPixelSize(6);
                font.setStyleStrategy(QFont::NoAntialias);
                p.setFont(font);
                p.setPen(QColor(0, 255, 0));
                const int totalW = qMax(1, QFontMetrics(font).horizontalAdvance(title + gap));
                const int textX = 111 - (scrollOffset % totalW);
                p.drawText(textX, 32, scrollText);
            }
            p.restore();
        }

        // kbps display at (111, 43) — 3 chars using text.bmp 5x6 font
        // khz display at (156, 43) — 2 chars using text.bmp 5x6 font
        if (!bmp.text.isNull() && currentPlaybackState() != QMediaPlayer::StoppedState) {
            auto drawSmallChar = [&](int dx, int dy, QChar ch) {
                QPoint cp = ::getTextCharPos(ch);
                if (cp.x() >= 0)
                    p.drawPixmap(dx, dy, bmp.text, cp.x(), cp.y(), 5, 6);
            };
            // kbps (3 digits, right-aligned)
            if (mediaBitrate > 0) {
                QString kbStr = QString::number(mediaBitrate).rightJustified(3, ' ');
                for (int i = 0; i < 3; i++)
                    drawSmallChar(111 + i * 5, 43, kbStr[i]);
            }
            // khz (2 digits)
            if (mediaSampleRate > 0) {
                QString khStr = QString::number(mediaSampleRate).rightJustified(2, ' ');
                for (int i = 0; i < 2; i++)
                    drawSmallChar(156 + i * 5, 43, khStr[i]);
            }
        }

        // Mono at (212,41) 27x12, stereo at (239,41) 29x12
        if (!bmp.monoster.isNull()) {
            // monoster.bmp: stereo on (0,0) / off (0,12), mono on (29,0) / off (29,12)
            bool isStereo = (mediaChannels >= 2);
            bool isMono = (mediaChannels == 1);
            bool playing = (currentPlaybackState() != QMediaPlayer::StoppedState);
            p.drawPixmap(212, 41, bmp.monoster, 29, (playing && isMono) ? 0 : 12, 27, 12);
            p.drawPixmap(239, 41, bmp.monoster, 0, (playing && isStereo) ? 0 : 12, 29, 12);
        }

        // Transport buttons from CBUTTONS.BMP — each 23x18, pressed row at y+18
        if (!bmp.cbuttons.isNull()) {
            auto drawBtn = [&](int id, int dx, int sx, int w, int h) {
                int sy = (pressedButton == id) ? h : 0;
                p.drawPixmap(dx, 88, bmp.cbuttons, sx, sy, w, h);
            };
            drawBtn(0, 16,  0,  23, 18);  // Previous
            drawBtn(1, 39,  23, 23, 18);  // Play
            drawBtn(2, 62,  46, 23, 18);  // Pause
            drawBtn(3, 85,  69, 23, 18);  // Stop
            drawBtn(4, 108, 92, 22, 18);  // Next
            // Eject: 22x16
            int ejY = (pressedButton == 5) ? 16 : 0;
            p.drawPixmap(136, 89, bmp.cbuttons, 114, ejY, 22, 16);
        }

        // Volume slider — 28 frames, each 68x13, spaced 15px apart in volume.bmp
        if (!bmp.volume.isNull()) {
            int frame = qBound(0, (volume * 27) / 255, 27);
            p.drawPixmap(107, 57, bmp.volume, 0, frame * 15, 68, 13);
            // Volume thumb: 14x11 at (0,422) normal, (15,422) pressed
            int thumbX = 107 + (volume * 51) / 255; // 68-14=54 range, but visually ~51
            int thumbSrcX = isDraggingVolume ? 15 : 0;
            p.drawPixmap(thumbX, 58, bmp.volume, thumbSrcX, 422, 14, 11);
        }

        // Balance/Pan slider — uses BALANCE.BMP (same format as volume)
        // Falls back to volume.bmp if balance isn't available
        if (!bmp.balance.isNull()) {
            int balNorm = qBound(0, (balance + 127) * 27 / 254, 27); // -127..+127 -> 0..27
            // Source sprite starts at x=9 in balance.bmp (matching Windows draw_panbar)
            p.drawPixmap(177, 57, bmp.balance, 9, balNorm * 15, 38, 13);
            int balThumbX = 177 + ((balance + 127) * 24) / 254;
            int balThumbSrcX = isDraggingBalance ? 0 : 15; // pressed=0, normal=15 (reversed from volume!)
            p.drawPixmap(balThumbX, 58, bmp.balance, balThumbSrcX, 422, 14, 11);
        } else if (!bmp.volume.isNull()) {
            // Fallback: draw balance using volume.bmp (cropped narrower)
            int balNorm = qBound(0, (balance + 127) * 27 / 254, 27);
            p.drawPixmap(177, 57, bmp.volume, 15, balNorm * 15, 38, 13);
            int balThumbX = 177 + ((balance + 127) * 24) / 254;
            p.drawPixmap(balThumbX, 58, bmp.volume, 0, 422, 14, 11);
        }

        // Position bar
        if (!bmp.posbar.isNull()) {
            p.drawPixmap(16, 72, bmp.posbar, 0, 0, 248, 10);
            if (trackLengthMs() > 0) {
                int thumbX = 16 + qBound(0, (int)(shownPosition() * 219 / trackLengthMs()), 219);
                int thumbSrcX = isDraggingPos ? 278 : 248;
                p.drawPixmap(thumbX, 72, bmp.posbar, thumbSrcX, 0, 29, 10);
            }
        }

        // Shuffle/Repeat/EQ/PL from SHUFREP.BMP
        if (!bmp.shufrep.isNull()) {
            p.drawPixmap(164, 89, bmp.shufrep, 28, shuffleOn ? 30 : 0, 47, 15);  // rows: off, off-pressed, on, on-pressed
            p.drawPixmap(210, 89, bmp.shufrep, 0, repeatOn ? 30 : 0, 28, 15);
            p.drawPixmap(219, 58, bmp.shufrep, 0, eqBtnOn ? 73 : 61, 23, 12);
            p.drawPixmap(242, 58, bmp.shufrep, 23, plBtnOn ? 73 : 61, 23, 12);
        }

        // Visualization area: (24,43) to (99,59) — 75x16
        if (visMode != 0 && currentPlaybackState() != QMediaPlayer::PlayingState)
            drawVisBackground(p, 24, 43, 75, 16);
        else if (visMode == 1) drawSpectrumAnalyzer(p);
        else if (visMode == 2) drawOscilloscope(p);
        else if (visMode == 3) drawVUMeter(p);
        
        // Double-size mode: scale 2x
        if (doubleSize && !shadeMode) {
            // Already handled by transform in actual paint
        }
    }

    // Clutterbar — O/A/I/D/V strip at (10,22), 8x43, from titlebar.bmp (304,0).
    // Lit letters live below it; A and D stay lit while always-on-top / double size are on.
    void drawClutterbar(QPainter &p) {
        auto &bmp = WinampBitmaps::instance();
        if (bmp.titlebar.isNull()) return;
        p.drawPixmap(10, 22, bmp.titlebar, 304, 0, 8, 43);
        if (alwaysOnTop) p.drawPixmap(10, 33, bmp.titlebar, 312, 55, 8, 7);
        if (doubleSize)  p.drawPixmap(10, 47, bmp.titlebar, 328, 69, 8, 8);
    }

    // Shade bar contents (layout as in Winamp 2 / webamp): mini spectrum (79,5 38x5),
    // time in text.bmp glyphs (127..156,4) and position slider (226,4 17x7).
    void drawShadeInfo(QPainter &p) {
        auto &bmp = WinampBitmaps::instance();
        if (currentPlaybackState() == QMediaPlayer::StoppedState) return;

        if (visMode != 0 && currentPlaybackState() == QMediaPlayer::PlayingState) {
            for (int i = 0; i < spectrumBands; i++) {                   // 19 bars, 1px wide + 1px gap
                int h = qBound(0, (int)(spectrumData[i] * 5.0f), 5);
                if (h > 0) p.fillRect(79 + i * 2, 10 - h, 1, h, visColors[17 - h * 3]);
            }
        }

        if (!bmp.text.isNull()) {
            qint64 ms = showRemainingTime ? trackLengthMs() - shownPosition() : shownPosition();
            int secs = (int)(qMax<qint64>(0, ms) / 1000);
            QString t = QString("%1%2%3")
                .arg(showRemainingTime ? '-' : ' ')
                .arg((secs / 60) % 100, 2, 10, QChar('0'))
                .arg(secs % 60, 2, 10, QChar('0'));
            static const int xs[5] = {127, 133, 138, 147, 152};  // 2px either side of the baked-in colon at x=144
            for (int i = 0; i < 5; i++) {
                QPoint cp = ::getTextCharPos(t[i]);
                if (cp.x() >= 0) p.drawPixmap(xs[i], 4, bmp.text, cp.x(), cp.y(), 5, 6);
            }
        }

        if (!bmp.titlebar.isNull() && trackLengthMs() > 0) {
            p.drawPixmap(226, 4, bmp.titlebar, 0, 36, 17, 7);
            int frac = qBound(0, (int)(shownPosition() * 14 / trackLengthMs()), 14);   // 17px track, 3px thumb
            p.drawPixmap(226 + frac, 4, bmp.titlebar, 20, 36, 3, 7);
        }
    }

    // Vis background as in Winamp: colour 0 with a grid of colour-1 dots, on the
    // same even-x/even-y grid main.bmp uses so it blends into the display.
    void drawVisBackground(QPainter &p, int x0, int y0, int w, int h) {
        p.fillRect(x0, y0, w, h, visColors[0]);
        for (int y = y0 + (y0 & 1); y < y0 + h; y += 2)
            for (int x = x0 + (x0 & 1); x < x0 + w; x += 2)
                p.fillRect(x, y, 1, 1, visColors[1]);
    }

    void drawSpectrumAnalyzer(QPainter &p) {
        const int visX = 24, visY = 43, visH = 16;
        // Fill background
        drawVisBackground(p, visX, visY, 75, visH);
        // Falloff-speed combo maps to a decay-rate multiplier; 1.0x (index 1, "Medium") matches
        // the original fixed rate exactly, so the default preference changes nothing.
        static const float kFalloffMul[4] = {0.5f, 1.0f, 1.75f, 2.5f};
        float barMul = kFalloffMul[qBound(0, saFalloffSpeed, 3)];
        float peakMul = kFalloffMul[qBound(0, saPeakFalloffSpeed, 3)];
        // 19 bars, each 3px wide, 1px gap
        for (int i = 0; i < spectrumBands; i++) {
            float val = spectrumData[i]; // 0.0 - 1.0 (log-scaled)
            int target = (int)(val * 16.0f);
            if (target > 15) target = 15;
            // Smooth falloff
            if (target > saBarHeight[i]) {
                saBarHeight[i] = target;
                saBarFalloffAccum[i] = 0.0f;
            } else if (saBarHeight[i] > 0) {
                saBarFalloffAccum[i] += barMul;
                int dec = (int)saBarFalloffAccum[i];
                if (dec > 0) {
                    saBarHeight[i] = qMax(0, saBarHeight[i] - dec);
                    saBarFalloffAccum[i] -= dec;
                }
            }
            int h = saBarHeight[i];
            // Draw bar with color gradient
            for (int j = 0; j < h; j++) {
                int colorIdx = 17 - (j * 15 / 15);
                if (colorIdx < 2) colorIdx = 2;
                if (colorIdx > 17) colorIdx = 17;
                int py = visY + visH - 1 - j;
                p.fillRect(visX + i * 4, py, 3, 1, visColors[colorIdx]);
            }
            // Peak dot
            if (showPeakDots) {
                if (h > saPeakHeight[i]) {
                    saPeakHeight[i] = h;
                    saPeakVel[i] = 0;
                } else {
                    saPeakVel[i] += 0.1f * peakMul;
                    saPeakHeight[i] -= (int)saPeakVel[i];
                    if (saPeakHeight[i] < 0) saPeakHeight[i] = 0;
                }
                if (saPeakHeight[i] > 0) {
                    int peakY = visY + visH - 1 - saPeakHeight[i];
                    p.fillRect(visX + i * 4, peakY, 3, 1, visColors[23]);
                }
            } else {
                saPeakHeight[i] = 0;
            }
        }
    }

    void drawOscilloscope(QPainter &p) {
        const int visX = 24, visY = 43, visH = 16;
        drawVisBackground(p, visX, visY, 75, visH);
        p.setPen(visColors[18]);
        int prevY = visY + visH / 2;
        for (int i = 0; i < 75; i++) {
            int cy = visY + visH / 2 - (int)(oscData[i] * (visH / 2));
            if (cy < visY) cy = visY;
            if (cy >= visY + visH) cy = visY + visH - 1;
            p.drawLine(visX + i, prevY, visX + i, cy);
            prevY = cy;
        }
    }

    // VU Meter — dual-channel level meter (matches Windows vu.cpp)
    void drawVUMeter(QPainter &p) {
        const int visX = 24, visY = 43, visH = 16;
        drawVisBackground(p, visX, visY, 75, visH);
        
        // Left channel
        int leftLevel = qBound(0, (int)(vuData[0] * 35), 35);
        for (int i = 0; i < leftLevel; i++) {
            int colorIdx = 17 - (i * 15 / 35);
            if (colorIdx < 2) colorIdx = 2;
            if (colorIdx > 17) colorIdx = 17;
            p.fillRect(visX + i * 2, visY, 1, 7, visColors[colorIdx]);
        }
        
        // Right channel
        int rightLevel = qBound(0, (int)(vuData[1] * 35), 35);
        for (int i = 0; i < rightLevel; i++) {
            int colorIdx = 17 - (i * 15 / 35);
            if (colorIdx < 2) colorIdx = 2;
            if (colorIdx > 17) colorIdx = 17;
            p.fillRect(visX + i * 2, visY + 9, 1, 7, visColors[colorIdx]);
        }
        
        // Labels
        p.setPen(visColors[1]);
        p.setFont(QFont("Courier", 5));
        p.drawText(visX + 72, visY + 6, "L");
        p.drawText(visX + 72, visY + 15, "R");
    }

    void keyPressEvent(QKeyEvent *event) override {
        if (event->modifiers() == Qt::AltModifier &&
            (event->key() == Qt::Key_G || event->key() == Qt::Key_E)) {
            togglePanel(event->key() == Qt::Key_G);
            return;
        }
        // Easter egg detection (matches Windows eggstat/eggstr from main.cpp)
        if (event->text().length() == 1) {
            QChar ch = event->text().at(0).toUpper();
            const QString egg1 = "NULLSOFT";
            const QString egg2 = "WINAMP";
            // Shift characters left, append new char
            for (int i = 0; i < 7; i++) eggStr[i] = eggStr[i + 1];
            eggStr[7] = ch.toLatin1();
            eggStr[8] = 0;
            
            if (QString(eggStr).endsWith(egg1)) {
                eggStat = 1;
                setWindowTitle("Winamp - \"It really whips the llama's ass!\"");
                QTimer::singleShot(3000, this, [this]() { 
                    setWindowTitle(QString::fromUtf8(kWinampWindowTitle)); 
                    eggStat = 0;
                });
            } else if (QString(eggStr).endsWith(egg2)) {
                eggStat = 2;
                setWindowTitle("Winamp - by Justin Frankel & the Nullsoft crew");
                QTimer::singleShot(3000, this, [this]() { 
                    setWindowTitle(QString::fromUtf8(kWinampWindowTitle)); 
                    eggStat = 0;
                });
            }
        }
        
        switch (event->key()) {
            case Qt::Key_Space:
                if (currentPlaybackState() == QMediaPlayer::PlayingState)
                    pausePlayback();
                else if (!currentFile.isEmpty())
                    playOrResume();
                else
                    openFile();
                break;
            case Qt::Key_V:
                if (event->modifiers() == Qt::NoModifier) {
                    stopPlayback();
                }
                break;
            case Qt::Key_C:
                pausePlayback();
                break;
            case Qt::Key_Z:
                playPrevious();
                break;
            case Qt::Key_B: {
                playNext();
                break;
            }
            case Qt::Key_X:
                // X = Play (like Windows Winamp)
                playOrResume();
                break;
            case Qt::Key_L:
                if (event->modifiers() & Qt::ControlModifier)
                    onPlayLocation();
                else
                    openFile();
                break;
            case Qt::Key_E:
                if (event->modifiers() == Qt::ControlModifier) {
                    toggleEasyMove();
                    break;
                }
                QWidget::keyPressEvent(event);
                return;
            case Qt::Key_J: {
                if (event->modifiers() & Qt::ControlModifier) {
                    // Ctrl+J = Jump to time (classic Winamp)
                    bool ok;
                    QString timeStr = QInputDialog::getText(this, "Jump to Time",
                        "Enter time (MM:SS or seconds):", QLineEdit::Normal, "", &ok);
                    if (ok && !timeStr.isEmpty()) {
                        qint64 jumpMs = 0;
                        if (timeStr.contains(':')) {
                            QStringList parts = timeStr.split(':');
                            if (parts.size() >= 2)
                                jumpMs = (parts[0].toInt() * 60 + parts[1].toInt()) * 1000;
                        } else {
                            jumpMs = timeStr.toInt() * 1000;
                        }
                        seekTrackMs(jumpMs);
                    }
                } else {
                    // J = Jump to file (classic Winamp)
                    onJumpToFile();
                }
                break;
            }
            case Qt::Key_D:
                if (event->modifiers() & Qt::ControlModifier) {
                    // Ctrl+D = Toggle double size
                    onToggleDoubleSize();
                }
                break;
            case Qt::Key_W:
                if (event->modifiers() & Qt::ControlModifier) {
                    // Ctrl+W = Toggle windowshade mode
                    onToggleShadeMode();
                }
                break;
            case Qt::Key_T:
                if (event->modifiers() & Qt::ControlModifier) {
                    // Ctrl+T = Toggle always on top
                    onToggleAlwaysOnTop(!alwaysOnTop);
                }
                break;
            case Qt::Key_P:
                if (event->modifiers() & Qt::ControlModifier) {
                    // Ctrl+P = Preferences
                    PreferencesDialog *prefs = new PreferencesDialog(this, buildPreferencesState());
                    connect(prefs, &PreferencesDialog::skinChanged, this, &WinampWindow::onSkinChanged);
                    connect(prefs, &PreferencesDialog::settingChanged, this, &WinampWindow::applyPreferenceChange);
                    prefs->setAttribute(Qt::WA_DeleteOnClose);
                    prefs->exec();
                }
                break;
            case Qt::Key_3:
                if (event->modifiers() & Qt::AltModifier) {
                    // Alt+3 = File info dialog (matches Windows WINAMP_EDIT_ID3 / in_infobox)
                    openFileInfoDialog(currentFile);
                }
                break;
            case Qt::Key_Left:
                seekTrackMs(qMax(qint64(0), trackPositionMs() - 5000));
                break;
            case Qt::Key_Right:
                seekTrackMs(trackPositionMs() + 5000);
                break;
            case Qt::Key_Up:
                volume = qMin(255, volume + 10);
                applyVolume();
                update();
                break;
            case Qt::Key_Down:
                volume = qMax(0, volume - 10);
                applyVolume();
                update();
                break;
            case Qt::Key_Plus:
            case Qt::Key_Equal:
                volume = qMin(255, volume + 10);
                applyVolume();
                update();
                break;
            case Qt::Key_Minus:
                volume = qMax(0, volume - 10);
                applyVolume();
                update();
                break;
            case Qt::Key_R:
                if (event->modifiers() == Qt::NoModifier) {
                    cycleRepeat();
                    update();
                }
                break;
            case Qt::Key_S:
                if (event->modifiers() == Qt::NoModifier) {
                    // S = Toggle shuffle
                    shuffleOn = !shuffleOn;
                    update();
                }
                break;
            default:
                QWidget::keyPressEvent(event);
                return;
        }
        event->accept();
    }

    void showContextMenu(QPoint globalPos) {
        const char *menuStyle = kWinampMenuStyle;

        QMenu menu;
        menu.setStyleSheet(menuStyle);
        
        // === Winamp main menu (matching Windows main.cpp top_menu) ===
        
        // -- Play submenu --
        QMenu *playMenu = menu.addMenu("Play");
        playMenu->setStyleSheet(menuStyle);
        QAction *playFileAct = playMenu->addAction("Play file...\tL");
        QAction *playLocAct = playMenu->addAction("Play location...\tCtrl+L");
        playMenu->addSeparator();
        playMenu->setToolTipsVisible(true);
        QAction *playCdAct = playMenu->addAction("Play Audio CD");
        QAction *playDvdAct = playMenu->addAction("Play DVD");
        QAction *playBrAct = playMenu->addAction("Play Blu-ray");
        configureDiscMenuAction(playCdAct, DiscKind::AudioCd);
        configureDiscMenuAction(playDvdAct, DiscKind::Dvd);
        configureDiscMenuAction(playBrAct, DiscKind::BluRay);
        playMenu->addSeparator();
        
        // -- Recent files submenu --
        QMenu *recentMenu = playMenu->addMenu("Recent files");
        recentMenu->setStyleSheet(menuStyle);
        auto &recent = RecentFilesManager::instance();
        if (recent.recentFiles.isEmpty()) {
            QAction *empty = recentMenu->addAction("(no recent files)");
            empty->setEnabled(false);
        } else {
            for (int i = 0; i < recent.recentFiles.size(); i++) {
                QAction *a = recentMenu->addAction(
                    QString("%1. %2").arg(i + 1).arg(QFileInfo(recent.recentFiles[i]).fileName()));
                a->setData(recent.recentFiles[i]);
            }
        }
        
        // -- Bookmarks submenu --
        QMenu *bmMenu = menu.addMenu("Bookmarks");
        bmMenu->setStyleSheet(menuStyle);
        QAction *addBmAct = bmMenu->addAction("Add current as bookmark");
        addBmAct->setEnabled(!currentFile.isEmpty());
        bmMenu->addSeparator();
        auto &bmMgr = BookmarkManager::instance();
        for (int i = 0; i < bmMgr.bookmarks.size(); i++) {
            QAction *a = bmMenu->addAction(bmMgr.bookmarks[i].title);
            a->setData("bm:" + QString::number(i));
        }
        if (bmMgr.bookmarks.isEmpty()) {
            QAction *empty = bmMenu->addAction("(no bookmarks)");
            empty->setEnabled(false);
        }
        
        menu.addSeparator();
        
        // -- Options submenu --
        QMenu *optMenu = menu.addMenu("Options");
        optMenu->setStyleSheet(menuStyle);
        QAction *aotAct = optMenu->addAction("Always on top\tCtrl+T");
        aotAct->setCheckable(true);
        aotAct->setChecked(alwaysOnTop);
        
        QAction *dsizeAct = optMenu->addAction("Double size\tCtrl+D");
        dsizeAct->setCheckable(true);
        dsizeAct->setChecked(doubleSize);
        
        QAction *shadeAct = optMenu->addAction("Windowshade mode\tCtrl+W");
        shadeAct->setCheckable(true);
        shadeAct->setChecked(shadeMode);

        QAction *easyMoveAct = optMenu->addAction("EasyMove\tCtrl+E");
        easyMoveAct->setCheckable(true);
        easyMoveAct->setChecked(easyMove);
        
        optMenu->addSeparator();
        QAction *prefsAct = optMenu->addAction("Preferences...\tCtrl+P");
        
        optMenu->addSeparator();
        QAction *stopAfterAct = optMenu->addAction("Stop after current");
        stopAfterAct->setCheckable(true);
        stopAfterAct->setChecked(stopAfterCurrent);
        
        // -- Playback submenu --
        QMenu *pbMenu = menu.addMenu("Playback");
        pbMenu->setStyleSheet(menuStyle);
        QAction *jumpTimeAct = pbMenu->addAction("Jump to time...\tCtrl+J");
        QAction *jumpFileAct = pbMenu->addAction("Jump to file...\tJ");
        pbMenu->addSeparator();
        
        QAction *shuffAct = pbMenu->addAction("Shuffle");
        shuffAct->setCheckable(true);
        shuffAct->setChecked(shuffleOn);
        
        // Repeat submenu
        QMenu *repMenu = pbMenu->addMenu("Repeat");
        repMenu->setStyleSheet(menuStyle);
        QAction *repOffAct = repMenu->addAction("Off");
        repOffAct->setCheckable(true);
        repOffAct->setChecked(!repeatOn);
        QAction *repAllAct = repMenu->addAction("Repeat all");
        repAllAct->setCheckable(true);
        repAllAct->setChecked(repeatOn && !repeatTrack);
        QAction *repOneAct = repMenu->addAction("Repeat track");
        repOneAct->setCheckable(true);
        repOneAct->setChecked(repeatOn && repeatTrack);
        
        // -- Windows submenu --
        QMenu *winMenu = menu.addMenu("Windows");
        winMenu->setStyleSheet(menuStyle);
        QAction *eqTogAct = winMenu->addAction("Equalizer\tAlt+G");
        eqTogAct->setCheckable(true);
        eqTogAct->setChecked(modernSkin.layout.hasEq ? modernSkin.layout.leftOpen : eqBtnOn);
        QAction *plTogAct = winMenu->addAction("Playlist editor\tAlt+E");
        plTogAct->setCheckable(true);
        plTogAct->setChecked(modernSkin.layout.hasPlaylist ? modernSkin.layout.rightOpen : plBtnOn);
        QAction *vidTogAct = winMenu->addAction("Video window");
        vidTogAct->setCheckable(true);
        vidTogAct->setChecked(videoWindow && videoWindow->isVisible());
        QAction *mlTogAct = winMenu->addAction("Media library\tAlt+L");
        mlTogAct->setCheckable(true);
        mlTogAct->setChecked(mediaLibraryWindow && mediaLibraryWindow->isVisible());
        winMenu->addSeparator();
        QAction *milkdropAct = winMenu->addAction("Milkdrop visualization");
        
        // -- Visualization submenu --
        QMenu *visMenu = menu.addMenu("Visualization");
        visMenu->setStyleSheet(menuStyle);
        QAction *visOffAct = visMenu->addAction("Off");
        visOffAct->setCheckable(true);
        visOffAct->setChecked(visMode == 0);
        QAction *visSpecAct = visMenu->addAction("Spectrum analyzer");
        visSpecAct->setCheckable(true);
        visSpecAct->setChecked(visMode == 1);
        QAction *visOscAct = visMenu->addAction("Oscilloscope");
        visOscAct->setCheckable(true);
        visOscAct->setChecked(visMode == 2);
        QAction *visVuAct = visMenu->addAction("VU meter");
        visVuAct->setCheckable(true);
        visVuAct->setChecked(visMode == 3);
        visMenu->addSeparator();
        QAction *visMilkdropAct = visMenu->addAction("Milkdrop visualization...");
        
        menu.addSeparator();
        
        QAction *aboutAct = menu.addAction("About Winamp...");
        menu.addSeparator();
        QAction *quitAct = menu.addAction("Exit");

        // === Handle selection ===
        QAction *sel = menu.exec(globalPos);
        if (!sel) return;
        
        if (sel == playFileAct) onPlayFile();
        else if (sel == playLocAct) onPlayLocation();
        else if (sel == playCdAct) playAudioCd();
        else if (sel == playDvdAct) playDvd();
        else if (sel == playBrAct) playBluRay();
        else if (sel == addBmAct) onAddBookmark();
        else if (sel == aotAct) onToggleAlwaysOnTop(sel->isChecked());
        else if (sel == dsizeAct) onToggleDoubleSize();
        else if (sel == shadeAct) onToggleShadeMode();
        else if (sel == easyMoveAct) easyMove = sel->isChecked();
        else if (sel == stopAfterAct) stopAfterCurrent = sel->isChecked();
        else if (sel == prefsAct) {
            PreferencesDialog *prefs = new PreferencesDialog(this, buildPreferencesState());
            connect(prefs, &PreferencesDialog::skinChanged, this, &WinampWindow::onSkinChanged);
            connect(prefs, &PreferencesDialog::settingChanged, this, &WinampWindow::applyPreferenceChange);
            prefs->setAttribute(Qt::WA_DeleteOnClose);
            prefs->exec();
        }
        else if (sel == jumpTimeAct) {
            bool ok;
            QString timeStr = QInputDialog::getText(this, "Jump to Time",
                "Enter time (MM:SS or seconds):", QLineEdit::Normal, "", &ok);
            if (ok && !timeStr.isEmpty()) {
                qint64 jumpMs = 0;
                if (timeStr.contains(':')) {
                    QStringList parts = timeStr.split(':');
                    if (parts.size() >= 2)
                        jumpMs = (parts[0].toInt() * 60 + parts[1].toInt()) * 1000;
                } else {
                    jumpMs = timeStr.toInt() * 1000;
                }
                seekTrackMs(jumpMs);
            }
        }
        else if (sel == jumpFileAct) onJumpToFile();
        else if (sel == shuffAct) { shuffleOn = sel->isChecked(); update(); }
        else if (sel == repOffAct) { repeatOn = false; repeatTrack = false; update(); }
        else if (sel == repAllAct) { repeatOn = true; repeatTrack = false; update(); }
        else if (sel == repOneAct) { repeatOn = true; repeatTrack = true; update(); }
        else if (sel == eqTogAct) togglePanel(true);
        else if (sel == plTogAct) togglePanel(false);
        else if (sel == vidTogAct) {
            if (sel->isChecked()) videoWindow->show(); else videoWindow->hide();
        }
        else if (sel == mlTogAct) {
            if (sel->isChecked()) mediaLibraryWindow->show(); else mediaLibraryWindow->hide();
        }
        else if (sel == milkdropAct) openMilkdrop();
        else if (sel == visOffAct) { visMode = 0; update(); }
        else if (sel == visSpecAct) { visMode = 1; update(); }
        else if (sel == visOscAct) { visMode = 2; update(); }
        else if (sel == visVuAct) { visMode = 3; update(); }
        else if (sel == visMilkdropAct) openMilkdrop();
        else if (sel == aboutAct) onShowAbout();
        else if (sel == quitAct) close();
        // Recent files
        else if (sel->data().toString().startsWith("/") || sel->data().toString().startsWith("file:")) {
            QString path = sel->data().toString();
            if (QFile::exists(path)) {
                playFile(path);
            }
        }
        // Bookmarks
        else if (sel->data().toString().startsWith("bm:")) {
            int idx = sel->data().toString().mid(3).toInt();
            if (idx >= 0 && idx < bmMgr.bookmarks.size()) {
                QString path = bmMgr.bookmarks[idx].path;
                if (path.startsWith("http://") || path.startsWith("https://"))
                    playUrl(path);
                else if (QFile::exists(path))
                    playFile(path);
            }
        }
    }

    // Mouse pos in skin coordinates: classic paint (incl. shade) is scaled 2x in double-size mode.
    QPoint skinPos(const QMouseEvent *event) const {
        QPoint p = waMousePos(event).toPoint();
        return (doubleSize && !isModernSkin) ? QPoint(p.x() / 2, p.y() / 2) : p;
    }

    void mousePressEvent(QMouseEvent *event) override {
        // ---- Modern skin mouse press handling ----
        if (isModernSkin) {
            int x = skinPos(event).x();
            int y = skinPos(event).y();
            
            if (event->button() == Qt::RightButton) {
                showContextMenu(waMouseGlobalPos(event));
                return;
            }
            
            if (event->button() != Qt::LeftButton) return;
            modernPressed = modernHit(QPoint(x, y));
            if (modernPressed >= 0) {
                const auto &c = modernSkin.layout.controls[modernPressed];
                if (c.tag == "slider") modernSlide(c, QPoint(x, y));
                update();
                return;
            }

            // Drag window (titlebar or empty area)
            isDragging = !waSystemMove(this);
            dragPosition = waMouseGlobalPos(event) - frameGeometry().topLeft();
            return;
        }
        
        // ---- Classic skin mouse press ----
        if (event->button() == Qt::RightButton) {
            int x = skinPos(event).x();
            int y = skinPos(event).y();
            // Right-click on repeat button: show repeat mode menu
            if (x >= 210 && x < 238 && y >= 89 && y < 104) {
                QMenu menu;
                menu.setStyleSheet(kWinampMenuStyle);
                QAction *repOffAct = menu.addAction("Repeat off");
                repOffAct->setCheckable(true);
                repOffAct->setChecked(!repeatOn);
                QAction *repAllAct = menu.addAction("Repeat all");
                repAllAct->setCheckable(true);
                repAllAct->setChecked(repeatOn && !repeatTrack);
                QAction *repOneAct = menu.addAction("Repeat track");
                repOneAct->setCheckable(true);
                repOneAct->setChecked(repeatOn && repeatTrack);
                QAction *sel = menu.exec(waMouseGlobalPos(event));
                if (sel == repOffAct) { repeatOn = false; repeatTrack = false; }
                else if (sel == repAllAct) { repeatOn = true; repeatTrack = false; }
                else if (sel == repOneAct) { repeatOn = true; repeatTrack = true; }
                update();
                return;
            }
            showContextMenu(waMouseGlobalPos(event));
            return;
        }
        int x = skinPos(event).x();
        int y = skinPos(event).y();
        
        // Time display area click: toggle elapsed/remaining
        if (x >= 36 && x < 99 && y >= 26 && y < 40) {
            showRemainingTime = !showRemainingTime;
            update();
            return;
        }
        
        // Visualization area click: (27,40)-(99,61)
        // Single click: cycle modes 0->1->2->3->0 (off/spectrum/osc/vu)
        // (double-click opens Milkdrop — handled in mouseDoubleClickEvent)
        if (x >= 27 && x < 99 && y >= 40 && y < 61) {
            visMode++;
            if (visMode > 3) visMode = 0;
            // Reset viz state when switching modes
            memset(saBarHeight, 0, sizeof(saBarHeight));
            memset(saPeakHeight, 0, sizeof(saPeakHeight));
            memset(saPeakVel, 0, sizeof(saPeakVel));
            update();
            return;
        }
        
        // Clutterbar buttons at x=10-18: O 25-33, A 33-40, I 40-47, D 47-55, V 55-62
        if (x >= 10 && x < 18 && y >= 22 && y < 65) {
            // O: options menu
            if (y < 33) {
                showContextMenu(waMouseGlobalPos(event));
                return;
            }
            // AOT (Always On Top) button
            if (y < 40) {
                alwaysOnTop = !alwaysOnTop;
                waSetStayOnTop(this, alwaysOnTop);
                reattachVideoOutput();
                show();
                update();
                return;
            }
            // File Info button
            if (y < 47) {
                // Show file info dialog (same as Alt+3)
                openFileInfoDialog(currentFile);
                return;
            }
            // Double Size button
            if (y < 55) {
                onToggleDoubleSize();
                return;
            }
            // V: visualization menu (not implemented; swallow the click)
            return;
        }
        
        // Title bar
        if (y < 14) {
            if (x >= 264 && x < 273) { close(); return; }           // Close
            if (x >= 244 && x < 253) { showMinimized(); return; }   // Minimize
            if (x >= 254 && x < 263) { onToggleShadeMode(); return; } // Windowshade
            if (shadeMode) {
                int btnId = getButtonAt(x, y);
                if (btnId >= 0) { pressedButton = btnId; return; }
                if (x >= 226 && x < 243 && trackLengthMs() > 0) { // Mini position bar
                    isDraggingPos = true;
                    seekDragPos = classicSeekPos(x);
                    update();
                    return;
                }
            }
            isDragging = !waSystemMove(this);
            dragPosition = waMouseGlobalPos(event) - frameGeometry().topLeft();
            return;
        }
        
        // Transport buttons
        int btnId = getButtonAt(x, y);
        if (btnId >= 0) {
            pressedButton = btnId;
            update();
            return;
        }
        
        // Shuffle button: (164,89) to (211,104)
        if (x >= 164 && x < 211 && y >= 89 && y < 104) {
            shuffleOn = !shuffleOn;
            update();
            return;
        }
        
        // Repeat button: (210,89) to (238,104)
        if (x >= 210 && x < 238 && y >= 89 && y < 104) {
            cycleRepeat();
            update();
            return;
        }
        
        // EQ button: (219,58) to (242,70)
        if (x >= 219 && x < 242 && y >= 58 && y < 70) {
            eqBtnOn = !eqBtnOn;
            if (eqBtnOn) {
                eqWindow->show();
                if (eqWindow->isSnapped()) eqWindow->followMain();
                else eqWindow->dockBelowMain();
            } else {
                eqWindow->hide();
            }
            update();
            return;
        }
        
        // PL button: (242,58) to (265,70)
        if (x >= 242 && x < 265 && y >= 58 && y < 70) {
            plBtnOn = !plBtnOn;
            if (plBtnOn) {
                playlistWindow->show();
                if (playlistWindow->isSnapped()) playlistWindow->followMain();
                else playlistWindow->dockRightOfMain();
            } else {
                playlistWindow->hide();
            }
            update();
            return;
        }
        
        // Volume slider: (107,57) to (175,70)
        if (x >= 107 && x <= 175 && y >= 57 && y <= 70) {
            isDraggingVolume = true;
            volume = ((x - 107) * 255) / 68;
            if (volume > 255) volume = 255;
            if (volume < 0) volume = 0;
            applyVolume();
            update();
            return;
        }
        
        // Balance slider: (177,57) to (215,70) 
        if (x >= 177 && x <= 215 && y >= 57 && y <= 70) {
            isDraggingBalance = true;
            balance = balanceFromX(x);
            // QAudioOutput cannot pan. processAudioBuffer applies this on the
            // PCM tap when that tap exists (Qt 6.8+).
            update();
            return;
        }
        
        // Position bar: (16,72) to (264,82)
        if (x >= 16 && x <= 264 && y >= 72 && y <= 82 && trackLengthMs() > 0) {
            isDraggingPos = true;
            seekDragPos = classicSeekPos(x);
            update();
            return;
        }

        // EasyMove: anything that was not a control drags the window.
        if (easyMove && event->button() == Qt::LeftButton) {
            isDragging = !waSystemMove(this);
            dragPosition = waMouseGlobalPos(event) - frameGeometry().topLeft();
            return;
        }
        
        update();
    }
    
    void mouseMoveEvent(QMouseEvent *event) override {
        int x = skinPos(event).x();
        int y = skinPos(event).y();
        
        // ---- Modern skin mouse move ----
        if (isModernSkin) {
            if (modernPressed >= 0) {
                const auto &c = modernSkin.layout.controls[modernPressed];
                if (c.tag == "slider") modernSlide(c, QPoint(x, y));
                return;
            }
            // Window drag
            if (isDragging) {
                move(waMouseGlobalPos(event) - dragPosition);
                reflowDockedWindows();
                return;
            }
            // Hover tracking
            int oldHover = modernHovered;
            modernHovered = modernHit(QPoint(x, y));
            if (oldHover != modernHovered) {
                update();
                QToolTip::hideText();
                if (showTooltips && modernHovered >= 0) {
                    const auto &c = modernSkin.layout.controls[modernHovered];
                    QString tip;
                    if (c.action == "EQ_TOGGLE")
                        tip = eqWindow->isEnabled() ? tr("Equalizer is on") : tr("Equalizer is off");
                    else if (c.action == "EQ_AUTO")
                        tip = eqWindow->isAutoEnabled() ? tr("Automatic presets are on") : tr("Automatic presets are off");
                    if (!tip.isEmpty()) QToolTip::showText(waMouseGlobalPos(event), tip, this, c.rect);
                }
            }
            return;
        }
        
        // ---- Classic skin mouse move ----
        // Update hovered button
        int oldHover = hoveredButton;
        hoveredButton = getButtonAt(x, y);
        if (oldHover != hoveredButton) update();
        
        // Show tooltips for controls (matching Windows tooltips)
        QString tooltip;
        if (y >= 88 && y <= 106) {
            if (x >= 16 && x < 39) tooltip = "Previous Track";
            else if (x >= 39 && x < 62) tooltip = "Play";
            else if (x >= 62 && x < 85) tooltip = "Pause";
            else if (x >= 85 && x < 108) tooltip = "Stop";
            else if (x >= 108 && x < 130) tooltip = "Next Track";
        } else if (y >= 89 && y <= 105 && x >= 136 && x < 158) {
            tooltip = "Eject / Open File";
        } else if (y >= 89 && y <= 104) {
            if (x >= 164 && x < 211) tooltip = "Toggle Shuffle";
            else if (x >= 210 && x < 238) tooltip = "Toggle Repeat";
        } else if (y >= 58 && y <= 70) {
            if (x >= 219 && x < 242) tooltip = "Toggle Equalizer";
            else if (x >= 242 && x < 265) tooltip = "Toggle Playlist";
        } else if (y >= 57 && y <= 70) {
            if (x >= 107 && x <= 175) tooltip = "Volume Control";
            else if (x >= 177 && x <= 215) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                tooltip = "Balance/Pan Control";
#else
                tooltip = "Balance needs Qt 6.8+ (this build has no audio tap, so pan is not applied)";
#endif
            }
        } else if (y >= 72 && y <= 82 && x >= 16 && x <= 264) {
            tooltip = "Seek Position";
        } else if (y >= 26 && y < 40 && x >= 36 && x < 99) {
            tooltip = "Time Display (click to toggle)";
        } else if (y >= 40 && y < 61 && x >= 27 && x < 99) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
            tooltip = "Visualization (click to cycle modes, double-click for Milkdrop)";
#else
            tooltip = "Visualization needs Qt 6.8+ (no audio tap in this build)";
#endif
        } else if (y >= 22 && y < 62 && x >= 10 && x < 18) {
            tooltip = y < 33 ? "Options menu" : y < 40 ? "Toggle Always On Top"
                    : y < 47 ? "File Info" : y < 55 ? "Toggle Double Size" : "Visualization menu";
        }
        
        if (showTooltips && !tooltip.isEmpty()) {
            QToolTip::showText(waMouseGlobalPos(event), tooltip, this);
        } else {
            QToolTip::hideText();
        }
        
        // Volume drag
        if (isDraggingVolume) {
            volume = ((x - 107) * 255) / 68;
            if (volume > 255) volume = 255;
            if (volume < 0) volume = 0;
            applyVolume();
            update();
        }
        
        // Balance drag
        if (isDraggingBalance) {
            balance = balanceFromX(x);
            update();
        }
        
        // Position drag
        if (isDraggingPos && trackLengthMs() > 0) {
            seekDragPos = classicSeekPos(x);
            update();
        }
        
        if (isDragging) {
            move(waMouseGlobalPos(event) - dragPosition);
            reflowDockedWindows();
        }
    }
    
    void mouseReleaseEvent(QMouseEvent *event) override {
        // ---- Modern skin mouse release ----
        if (isModernSkin) {
            if (isDragging) {
                isDragging = false;
                // Re-attract children that were near snap edges after the drag
                if (eqWindow) eqWindow->checkSnap();
                if (playlistWindow) playlistWindow->checkSnap();
                if (videoWindow) videoWindow->checkSnap();
                reflowDockedWindows();
            }
            if (modernPressed >= 0) {
                const int index = modernPressed;
                modernPressed = -1;
                const auto &c = modernSkin.layout.controls[index];
                if (c.tag == "slider") {
                    modernSlide(c, skinPos(event));
                    if (c.action == "SEEK") commitSeekDrag();
                } else if (modernHit(skinPos(event)) == index) {
                    QToolTip::hideText();
                    modernAction(c, skinPos(event));
                }
                update();
            }
            isDragging = false;
            return;
        }
        
        // ---- Classic skin mouse release ----
        if (pressedButton >= 0) {
            int x = skinPos(event).x();
            int y = skinPos(event).y();
            int btnId = getButtonAt(x, y);
            
            if (btnId == pressedButton) {
                switch (btnId) {
                    case 0:                                       // Previous
                        playPrevious();
                        break;
                    case 1:                                          // Play
                        playOrResume();
                        break;
                    case 2: fadeThenExecute([this]() { pausePlayback(); }); break;  // Pause
                    case 3: fadeThenExecute([this]() { stopPlayback(); }); break;   // Stop
                    case 4: {                                        // Next
                        playNext();
                        break;
                    }
                    case 5: openFile(); break;                       // Eject
                }
            }
            pressedButton = -1;
            update();
        }
        
        const bool wasDragging = isDragging;
        isDraggingVolume = false;
        isDraggingBalance = false;
        isDraggingPos = false;
        commitSeekDrag();
        isDragging = false;
        update();   // clear pressed thumbs and the volume/balance readout
        if (wasDragging) {
            // After moving main, re-attach any child that is still near a snap edge
            // and reflow already-docked ones so the stack stays flush.
            if (eqWindow) eqWindow->checkSnap();
            if (playlistWindow) playlistWindow->checkSnap();
            reflowDockedWindows();
        }
    }
    
    void openFile() {
        QString fileName = QFileDialog::getOpenFileName(this, "Open Audio File", "",
            audioFileDialogFilter());
        if (!fileName.isEmpty()) {
            if (isCuePath(fileName) || !matchingCueForAudio(fileName).isEmpty() || isPlaylistPath(fileName)) {
                playFile(fileName);
                return;
            }
            playlistWindow->addTrack(fileName);
            playlistWindow->setCurrentTrackIndex(playlistWindow->trackCount() - 1);
            playTrack(fileName);
        }
    }
    
    // Drag-and-drop on main window (matches Windows ole.cpp)
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (event->mimeData()->hasUrls())
            event->acceptProposedAction();
    }
    
    void dropEvent(QDropEvent *event) override {
        const QMimeData *mimeData = event->mimeData();
        if (mimeData->hasUrls()) {
            QList<QUrl> urls = mimeData->urls();
            for (const QUrl &url : urls) {
                QString path = url.toLocalFile();
                if (!path.isEmpty()) {
                    QFileInfo fi(path);
                    if (fi.isDir()) {
                        // Add all audio files from directory
                        QDir dir(path);
                        QStringList filters = mediaDirectoryFilters();
                        QStringList files = dir.entryList(filters, QDir::Files, QDir::Name);
                        for (const QString &f : files)
                            playlistWindow->addTrack(dir.absoluteFilePath(f));
                    } else if (isCuePath(path) || !matchingCueForAudio(path).isEmpty()) {
                        openCueSheet(isCuePath(path) ? path : matchingCueForAudio(path));
                    } else {
                        playlistWindow->addTrack(path);
                    }
                }
            }
            // Play the first dropped file
            if (!urls.isEmpty()) {
                QString firstPath = urls.first().toLocalFile();
                if (!firstPath.isEmpty() && QFileInfo(firstPath).isFile() &&
                    !isCuePath(firstPath) && matchingCueForAudio(firstPath).isEmpty()) {
                    playFile(firstPath);
                }
            }
            event->acceptProposedAction();
        }
    }
    
    void resetMeters() {
        memset(saBarHeight, 0, sizeof(saBarHeight));
        memset(saBarFalloffAccum, 0, sizeof(saBarFalloffAccum));
        memset(saPeakHeight, 0, sizeof(saPeakHeight));
        memset(saPeakVel, 0, sizeof(saPeakVel));
        memset(spectrumData, 0, sizeof(spectrumData));
        memset(oscData, 0, sizeof(oscData));
        memset(vuData, 0, sizeof(vuData));
    }

    void watchPlayer(QMediaPlayer *p) {
        if (!p)
            return;
        connect(p, &QMediaPlayer::playbackStateChanged, this, [this, p]() {
            // The idle gapless player can stop while the active one is playing.
            if (p != player || p->playbackState() == QMediaPlayer::PlayingState) return;
            if (crossfadeActive && p->playbackState() == QMediaPlayer::PausedState && nextPlayer)
                nextPlayer->pause();
            resetMeters();
            update();
        });
        connect(p, &QMediaPlayer::positionChanged, this, [this, p](qint64) {
            if (p == player)
                update();
        });
        connect(p, &QMediaPlayer::hasVideoChanged, this, [this, p](bool hasVideo) {
            if (p == player)
                applyVideoAvailability(hasVideo);
        });
        connect(p, &QMediaPlayer::seekableChanged, this, [this, p](bool) {
            if (p == player) applyCueSeek();
        });
        connect(p, &QMediaPlayer::mediaStatusChanged, this, [this, p](QMediaPlayer::MediaStatus status) {
            if (p == player && (status == QMediaPlayer::LoadedMedia ||
                status == QMediaPlayer::BufferedMedia || status == QMediaPlayer::BufferingMedia))
                applyCueSeek();
            handleActiveMediaStatus(p, status);
        });
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        connect(p, &QMediaPlayer::metaDataChanged, this, [this, p]() {
            if (p == player)
                refreshActiveMetadata();
        });
#else
        connect(p, QOverload<>::of(&QMediaPlayer::metaDataChanged), this, [this, p]() {
            if (p == player)
                refreshActiveMetadata();
        });
#endif
    }

    void applyVideoAvailability(bool hasVideo) {
        if (!videoWindow)
            return;
        const bool want = playingVideoFile || discChapterNav;
        videoWindow->setHasVideo(want && (hasVideo || playingVideoFile || discChapterNav));
        if (want) {
            videoWindow->show();
            videoWindow->raise();
        } else {
            videoWindow->setHasVideo(false);
            videoWindow->hide();
        }
    }

    void routeVideoWindow(const QString &path) {
        playingVideoFile = TagMetadata::isVideoContainer(path);
        applyVideoAvailability(playingVideoFile);
    }

    void syncVideoFromActivePlayer() {
        if (!player)
            return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        applyVideoAvailability(player->hasVideo());
#else
        applyVideoAvailability(player->isVideoAvailable());
#endif
    }

    // Move sinks that were bound to a specific QMediaPlayer onto the one
    // currently pointed at by `player`.
    void attachActivePlayerOutputs() {
        if (player && nextPlayer && videoWindow) {
            nextPlayer->setVideoOutput(static_cast<QVideoWidget *>(nullptr));
            player->setVideoOutput(videoWindow->getVideoWidget());
        }
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        if (player && nextPlayer && audioBufferOutput) {
            nextPlayer->setAudioBufferOutput(nullptr);
            player->setAudioBufferOutput(audioBufferOutput);
        }
#endif
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        if (mprisPlayer && player)
            mprisPlayer->setActivePlayer(player, audioOutput);
#endif
        if (eqDspActive)
            waSetOutputVolume(player, audioOutput, 0.0f);
        else
            waSetOutputVolume(player, audioOutput, volume / 255.0f);
        waSetOutputVolume(nextPlayer, nextAudioOutput, volume / 255.0f);
    }

    void refreshActiveMetadata() {
        if (!player)
            return;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        QMediaMetaData md = player->metaData();
        QVariant br = md.value(QMediaMetaData::AudioBitRate);
        if (br.isValid())
            mediaBitrate = br.toInt() / 1000;
        QString title = md.value(QMediaMetaData::Title).toString();
        QString artist;
        QVariant artistVar = md.value(QMediaMetaData::ContributingArtist);
        if (artistVar.canConvert<QStringList>())
            artist = artistVar.toStringList().join(", ");
        else
            artist = artistVar.toString();
        QString newMetaTitle;
        if (!title.isEmpty())
            newMetaTitle = artist.isEmpty() ? title : (artist + " - " + title);
#else
        QVariant br = player->metaData("AudioBitRate");
        if (br.isValid())
            mediaBitrate = br.toInt() / 1000;
        QString title = player->metaData("Title").toString();
        QString artist = player->metaData("Author").toString();
        QString newMetaTitle;
        if (!title.isEmpty())
            newMetaTitle = artist.isEmpty() ? title : (artist + " - " + title);
#endif
        if (videoWindow) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
            const QSize resolution = md.value(QMediaMetaData::Resolution).toSize();
#else
            const QSize resolution = player->metaData(QStringLiteral("Resolution")).toSize();
#endif
            if (!resolution.isEmpty())
                videoWindow->setNativeVideoSize(resolution);
        }
        if (!newMetaTitle.isEmpty() && newMetaTitle != metaTitle) {
            metaTitle = newMetaTitle;
            if (showSongNotifications && trayIcon)
                trayIcon->showMessage("Winamp", metaTitle, QSystemTrayIcon::Information, 3000);
        } else if (!newMetaTitle.isEmpty()) {
            metaTitle = newMetaTitle;
        }
        updateTrayTooltip();
        if (videoWindow)
            videoWindow->setStatusText(metaTitle);
    }

    void handleActiveMediaStatus(QMediaPlayer *source, QMediaPlayer::MediaStatus status) {
        if (retiring || source != player)
            return;

        if (streamViaReplyActive) {
            if (status == QMediaPlayer::BufferedMedia ||
                status == QMediaPlayer::BufferingMedia ||
                status == QMediaPlayer::LoadedMedia) {
                streamViaReplyActive = false;
            } else if (status == QMediaPlayer::InvalidMedia ||
                       status == QMediaPlayer::NoMedia) {
                fallbackToDirectStream();
                return;
            }
        }

        if (status != QMediaPlayer::EndOfMedia)
            return;

        if (stopAfterCurrent) {
            stopAfterCurrent = false;
            stopPlayback();
            update();
            return;
        }

        if (repeatOn && repeatTrack) {
            cancelCrossfade();
            cueAtEnd = false;
            player->setPosition(activeCueStartMs);
            player->play();
            return;
        }

        // An edit can land between preloading and this end-of-track event.
        // Never promote a player based on the presence of a URL alone.
        const int nextIdx = successorIndex();
        if (preloadMatches(nextIdx)) {
            // The next player may already be running for a crossfade. Drop the
            // fade flag without pausing it, then let the normal gapless swap
            // take the PCM tap. The buffer output itself is not destroyed.
            crossfadeActive = false;
            crossfadeOutGain = 1.f;
            cancelFade();
            ++playbackGeneration;
            std::swap(player, nextPlayer);
            std::swap(audioOutput, nextAudioOutput);

            playlistWindow->setCurrentTrackIndex(nextIdx);
            currentFile = playlistWindow->trackAt(nextIdx);
            playlistWindow->notePlayingTrack(currentFile);
            const CueSpan span = playlistWindow->spanAt(nextIdx);
            activeCueStartMs = span.startMs;
            activeCueEndMs = span.endMs;
            cueAtEnd = false;
            cueSeekPending = span.startMs > 0;
            attachActivePlayerOutputs();
            applyCueSeek();
            player->play();
            metaTitle = span.title;
            routeVideoWindow(currentFile);

            if (!currentFile.isEmpty())
                RecentFilesManager::instance().addFile(currentFile);
            updateTrayTooltip();
            if (showSongNotifications && trayIcon) {
                QString title = metaTitle.isEmpty() ? QFileInfo(currentFile).completeBaseName() : metaTitle;
                if (!title.isEmpty())
                    trayIcon->showMessage("Winamp", title, QSystemTrayIcon::Information, 3000);
            }
            // Metadata and hasVideo may already have been delivered while this
            // player was the idle one, before it became `player`.
            refreshActiveMetadata();
            syncVideoFromActivePlayer();
            preloadNextTrack();
            return;
        }

        cancelCrossfade();
        if (nextPlayer && !waSource(nextPlayer).isEmpty())
            waSetSource(nextPlayer, QUrl());
        playNext();
    }

    int successorIndex() const {
        if (!playlistWindow || shuffleOn || (repeatOn && repeatTrack) ||
            playlistWindow->queuedTrack() >= 0) return -1;
        const int count = playlistWindow->trackCount();
        if (!count) return -1;
        int current = playlistWindow->playingTrackIndex();
        if (current < 0) current = playlistWindow->currentTrackIndex();
        if (current + 1 < count) return current + 1;
        return repeatOn ? 0 : -1;
    }

    QUrl successorSource(int index) const {
        if (index < 0 || !playlistWindow) return {};
        const QString file = playlistWindow->trackAt(index);
        const int current = playlistWindow->playingTrackIndex();
        if (file.isEmpty() || isDiscLocation(file) || Chiptune::isChiptuneFile(file) || chiptuneActive ||
            (current >= 0 && isDiscLocation(playlistWindow->trackAt(current)))) return {};
        if (isRemoteMediaLocation(file)) return QUrl::fromUserInput(file);
        return QFile::exists(file) ? QUrl::fromLocalFile(file) : QUrl();
    }

    bool preloadMatches(int index) const {
        if (!nextPlayer || index < 0) return false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        if (waSourceGate().requests.value(nextPlayer).pending) return false;
#endif
        const QUrl source = waSource(nextPlayer);
        return source.isValid() && source == successorSource(index);
    }

    // Always clear the idle player when there is no successor. After a swap
    // it still contains the track that just finished.
    void preloadNextTrack() {
        if (retiring || !nextPlayer) return;
        waSetSource(nextPlayer, successorSource(successorIndex()));
    }

public:
    void playAudioCd() { startDisc(DiscKind::AudioCd); }
    void playDvd() { startDisc(DiscKind::Dvd); }
    void playBluRay() { startDisc(DiscKind::BluRay); }

    void resetTrackState() {
        cancelFade();
        cancelCrossfade();
        if (playlistWindow) playlistWindow->cancelFolderAutoplay();
        if (chiptunePlayer && (chiptuneActive || chiptunePlayer->isLoaded())) {
            chiptunePlayer->unload();
            chiptuneActive = false;
        }
        chiptuneEqReady = false;
        activeCueStartMs = 0;
        activeCueEndMs = -1;
        cueAtEnd = cueSeekPending = false;
        seekDragPos = -1;
    }

    void playTrack(QString fileName) {
        if (retiring || fileName.isEmpty()) return;
        if (!isDiscLocation(fileName) && !isRemoteMediaLocation(fileName) && !QFile::exists(fileName))
            return;
        if ((isPlaylistPath(fileName) || isCuePath(fileName)) && !isRemoteMediaLocation(fileName)) {
            playFile(fileName);
            return;
        }
        resetTrackState();
        // Drop in-flight DNS from the previous track before starting this one.
        // playUrl / playFile bump the generation again for their own callbacks.
        ++playbackGeneration;
        if (isDiscLocation(fileName)) {
            playDiscLocation(fileName);
            return;
        }
        discChapterNav = false;
        discChaptersMs.clear();
        releaseCdPcm();
        if (isRemoteMediaLocation(fileName)) {
            if (playlistWindow)
                playlistWindow->notePlayingTrack(fileName);
            playUrl(fileName);
            return;
        }
        if (QFile::exists(fileName)) {
            streamViaReplyActive = streamDirectFallbackTried = false;
            pendingStreamUrl = QUrl();
            cleanupNetworkStream();
            if (playlistWindow)
                playlistWindow->notePlayingTrack(fileName);
            currentFile = fileName;
            // Reset media info — will be refreshed by metaDataChanged and processAudioBuffer
            mediaBitrate = 0;
            mediaSampleRate = 0;
            mediaChannels = 0;
            if (Chiptune::isChiptuneFile(fileName) && chiptunePlayer) {
                routeVideoWindow(fileName);
                if (player) {
                    player->stop();
                    waSetSource(player, QUrl());
                }
                if (nextPlayer) {
                    nextPlayer->stop();
                    waSetSource(nextPlayer, QUrl());
                }
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
                if (eqDspActive)
                    releaseDspOutput();
#endif
                QString err;
                if (!chiptunePlayer->load(fileName, &err)) {
                    qWarning() << "Chiptune load failed:" << fileName << err;
                    metaTitle = QFileInfo(fileName).completeBaseName();
                    update();
                    return;
                }
                chiptuneActive = true;
                const Chiptune::Metadata &cm = chiptunePlayer->metadata();
                mediaSampleRate = cm.sampleRate / 1000;
                mediaChannels = cm.channels;
                mediaBitrate = 0;
                metaTitle = TagMetadata::displayTitle(fileName);
                if (videoWindow)
                    videoWindow->setStatusText(metaTitle);
                if (eqWindow && eqWindow->isAutoEnabled())
                    eqWindow->autoLoadPreset(fileName);
                chiptunePlayer->play();
                RecentFilesManager::instance().addFile(fileName);
                updateTrayTooltip();
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
                if (mprisPlayer)
                    mprisPlayer->notifyStateChanged();
#endif
                update();
                if (showSongNotifications && trayIcon) {
                    QString title = metaTitle.isEmpty() ? QFileInfo(fileName).completeBaseName() : metaTitle;
                    trayIcon->showMessage("Winamp", title, QSystemTrayIcon::Information, 3000);
                }
                return;
            }
            // TagLib first (Winamp 2.x reads ID3 on open); Qt Multimedia may refine later.
            routeVideoWindow(fileName);
            metaTitle = TagMetadata::displayTitle(fileName);
            if (videoWindow)
                videoWindow->setStatusText(metaTitle);
            {
                MediaAudioInfo ainfo = TagMetadata::readAudioInfo(fileName);
                if (ainfo.bitrateKbps > 0)
                    mediaBitrate = ainfo.bitrateKbps;
                if (ainfo.sampleRate > 0)
                    mediaSampleRate = ainfo.sampleRate;
                if (ainfo.channels > 0)
                    mediaChannels = ainfo.channels;
            }
            
            // Auto-load EQ preset if AUTO is enabled (matches Windows eq_autoload from Play.cpp line 58)
            if (eqWindow && eqWindow->isAutoEnabled()) {
                eqWindow->autoLoadPreset(fileName);
            }

            qint64 cueStart = 0;
            qint64 cueEnd = -1;
            if (playlistWindow) {
                int idx = playlistWindow->currentTrackIndex();
                if (idx < 0 || playlistWindow->trackAt(idx) != fileName)
                    idx = playlistWindow->allTracks().indexOf(fileName);
                if (idx >= 0) {
                    const CueSpan span = playlistWindow->spanAt(idx);
                    cueStart = span.startMs;
                    cueEnd = span.endMs;
                    if (!span.title.isEmpty())
                        metaTitle = span.title;
                }
            }
            // A source switch can drain the previous load in a nested event
            // loop. Arm this row only once its own request has been applied.
            const auto generation = playbackGeneration;
            waSetSource(player, QUrl::fromLocalFile(fileName), [this, generation, cueStart, cueEnd]() {
                if (retiring || generation != playbackGeneration) return;
                activeCueStartMs = cueStart;
                activeCueEndMs = cueEnd;
                cueSeekPending = cueStart > 0;
                applyCueSeek();
                player->play();
                applyCueSeek();
            });
            if (generation != playbackGeneration) return;
            RecentFilesManager::instance().addFile(fileName);
            updateTrayTooltip();
            update();
            
            // Show song change notification (matches Windows balloon tooltips)
            if (showSongNotifications && trayIcon) {
                QString title = metaTitle.isEmpty() ? QFileInfo(fileName).completeBaseName() : metaTitle;
                trayIcon->showMessage("Winamp", title, QSystemTrayIcon::Information, 3000);
            }
            
            // Preload next track for gapless playback
            if (playlistWindow && playlistWindow->playingTrackIndex() >= 0)
                preloadNextTrack();
            else if (nextPlayer)
                waSetSource(nextPlayer, QUrl());
        }
    }

    void openFileInfoDialog(const QString &path) {
        if (path.isEmpty())
            return;
        auto *dlg = new FileInfoDialog(path, player, this);
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        connect(dlg, &FileInfoDialog::tagsSaved, this, [this](const QString &p) {
            if (playlistWindow)
                playlistWindow->rebuildListDisplay();
            if (p == currentFile) {
                metaTitle = TagMetadata::displayTitle(p);
                updateTrayTooltip();
                update();
            }
        });
        dlg->exec();
    }
    
    // Apply volume to audio outputs — respects EQ DSP path
    // When EQ DSP is active, volume is applied in the DSP chain, not via QAudioOutput
    void applyVolume() {
        if (crossfadeActive)
            return;
        if (!eqDspActive) {
            waSetOutputVolume(player, audioOutput, volume / 255.0f);
        }
        // nextAudioOutput always gets volume (it plays before DSP takes over)
        waSetOutputVolume(nextPlayer, nextAudioOutput, volume / 255.0f);
    }

    // Stop an in-progress crossfade and restore the saved volume. Used by
    // manual next, previous, and playTrack. Does not destroy either player
    // or the PCM tap.
    void cancelCrossfade() {
        if (!crossfadeActive && crossfadeOutGain == 1.f)
            return;
        crossfadeActive = false;
        crossfadeOutGain = 1.f;
        if (nextPlayer) nextPlayer->stop();
        applyVolume();
    }

    void tickCrossfade() {
        if (!player || retiring)
            return;
        const qint64 fileEnd = activeCueEndMs >= 0 ? activeCueEndMs : player->duration();
        const qint64 dur = qMax(qint64(0), fileEnd - activeCueStartMs);
        const qint64 pos = qMax(qint64(0), player->position() - activeCueStartMs);
        if (!crossfadeWouldStart(pos, dur) && !crossfadeActive)
            return;
        if (crossfadeActive && player->playbackState() == QMediaPlayer::PausedState) {
            if (nextPlayer) nextPlayer->pause();
            return;
        }
        if (!crossfadeOn || crossfadeSeconds <= 0 || dur <= 0 ||
            player->playbackState() != QMediaPlayer::PlayingState || stopAfterCurrent ||
            shuffleOn || (repeatOn && repeatTrack) ||
            !nextPlayer || !waSource(nextPlayer).isValid()) {
            if (crossfadeActive)
                cancelCrossfade();
            return;
        }
        if (activeCueEndMs >= 0) {
            if (crossfadeActive)
                cancelCrossfade();
            return;
        }
        const int upcoming = successorIndex();
        if (!preloadMatches(upcoming)) {
            cancelCrossfade();
            preloadNextTrack();
            return;
        }
        if (playlistWindow->spanAt(upcoming).startMs > 0) {
            cancelCrossfade();
            return;
        }
        const qint64 windowMs = qint64(crossfadeSeconds) * 1000;
        const qint64 remain = dur - pos;
        if (remain > windowMs) {
            if (crossfadeActive)
                cancelCrossfade();
            return;
        }
        if (!crossfadeActive) {
            crossfadeActive = true;
            waSetOutputVolume(nextPlayer, nextAudioOutput, 0.f);
        }
        if (nextPlayer->playbackState() != QMediaPlayer::PlayingState)
            nextPlayer->play();
        const float t = qBound(0.f, 1.f - float(remain) / float(windowMs), 1.f);
        crossfadeOutGain = 1.f - t;
        const float full = volume / 255.f;
        if (!eqDspActive)
            waSetOutputVolume(player, audioOutput, full * crossfadeOutGain);
        waSetOutputVolume(nextPlayer, nextAudioOutput, full * t);
    }

    // Preferences > Playback > "Fade on stop/pause". Ramps the active output volume down before
    // running the real pause/stop action, then restores the normal volume level via applyVolume()
    // (safe: by then the player is already paused/stopped, so nothing audible happens).
    // Scoped to the primary mouse-click transport buttons only (see mouseReleaseEvent) - not
    // wired into tray/MPRIS/remote-control paths, to keep the change to playback logic minimal.
    QTimer *pendingFade = nullptr;
    void cancelFade() {
        if (!pendingFade) return;
        pendingFade->stop();
        pendingFade->deleteLater();
        pendingFade = nullptr;
        applyVolume();
    }

    void fadeThenExecute(std::function<void()> action) {
        cancelFade();
        if (playlistWindow) playlistWindow->cancelFolderAutoplay();
        if (!fadeOnStopPause || !audioOutput || waOutputVolume(player, audioOutput) <= 0.001f) {
            action();
            return;
        }
        const int steps = 8;
        const float startVol = waOutputVolume(player, audioOutput);
        auto step = std::make_shared<int>(0);
        QTimer *fadeTimer = pendingFade = new QTimer(this);
        connect(fadeTimer, &QTimer::timeout, this, [this, fadeTimer, action, startVol, steps, step]() {
            (*step)++;
            float v = startVol * (1.0f - float(*step) / steps);
            waSetOutputVolume(player, audioOutput, qMax(0.0f, v));
            if (*step >= steps) {
                fadeTimer->stop();
                fadeTimer->deleteLater();
                pendingFade = nullptr;
                action();
                applyVolume();
            }
        });
        fadeTimer->start(20);
    }

    // Preferences > Playback > "Playback thread priority". Linux has no equivalent to the
    // Windows thread-priority knob the original setting mapped to; the closest honest analogue
    // is process niceness. Best-effort: raising priority below 0 requires CAP_SYS_NICE and will
    // silently no-op without it, same as `renice` for an unprivileged user.
    void applyPlaybackPriority() {
        static const int niceValues[6] = {19, 10, 5, 0, -5, -10}; // Idle..Highest
        int idx = qBound(0, playbackPriorityIndex, 5);
        setpriority(PRIO_PROCESS, 0, niceValues[idx]);
    }
    
    void updateDisplay() {
        if (!cueAtEnd && player && activeCueEndMs >= 0 &&
            player->playbackState() == QMediaPlayer::PlayingState &&
            cueEndReached(player->position())) {
            cueAtEnd = true;
            const int idx = playlistWindow ? playlistWindow->playingTrackIndex() : -1;
            const int count = playlistWindow ? playlistWindow->trackCount() : 0;
            if (stopAfterCurrent) {
                stopAfterCurrent = false;
                stopPlayback();
            } else if (repeatOn && repeatTrack) {
                cueAtEnd = false;
                player->setPosition(activeCueStartMs);
                player->play();
            } else if (count > 0 && (playlistWindow->queuedTrack() >= 0 ||
                       (idx >= 0 && (idx + 1 < count || repeatOn))))
                playNext();
            else
                player->pause();
        }
        tickCrossfade();
        update();
    }

    int getButtonAt(int x, int y) {
        if (shadeMode) {                            // mini transport in the shade bar
            if (y < 2 || y >= 12) return -1;
            if (x >= 169 && x < 177) return 0;
            if (x >= 177 && x < 187) return 1;
            if (x >= 187 && x < 197) return 2;
            if (x >= 197 && x < 206) return 3;
            if (x >= 206 && x < 215) return 4;
            if (x >= 216 && x < 225) return 5;
            return -1;
        }
        if (y >= 88 && y <= 106) {
            if (x >= 16 && x < 39)  return 0;  // Previous
            if (x >= 39 && x < 62)  return 1;  // Play
            if (x >= 62 && x < 85)  return 2;  // Pause
            if (x >= 85 && x < 108) return 3;  // Stop
            if (x >= 108 && x < 130) return 4; // Next
        }
        if (y >= 89 && y <= 105 && x >= 136 && x < 158) return 5; // Eject
        return -1;
    }
    
    void closeEvent(QCloseEvent *event) override {
        saveAllSettings();
        event->accept();
        QApplication::quit();
    }
    
    void saveAllSettings() {
        QSettings s(configPath(), QSettings::IniFormat);
        writeSettings(s);
    }

    void writeSettings(QSettings &s) {
        if (!activeSkinPath.isEmpty())
            s.setValue("skin", activeSkinPath);
        else
            s.remove("skin");
        s.beginGroup("MainWindow");
        s.setValue("x", x());
        s.setValue("y", y());
        s.endGroup();
        
        s.beginGroup("Playback");
        s.setValue("volume", volume);
        s.setValue("balance", balance);
        s.setValue("shuffle", shuffleOn);
        s.setValue("repeat", repeatOn);
        s.setValue("repeatTrack", repeatTrack);
        s.setValue("eqVisible", eqBtnOn);
        s.setValue("plVisible", plBtnOn);
        s.setValue("visMode", visMode);
        s.setValue("showRemainingTime", showRemainingTime);
        if (!currentFile.isEmpty()) {
            s.setValue("lastFile", currentFile);
            int row = playlistWindow->playingTrackIndex();
            if (row < 0 && playlistWindow->trackAt(playlistWindow->currentTrackIndex()) == currentFile)
                row = playlistWindow->currentTrackIndex();
            s.setValue("lastRow", row);
            s.setValue("lastStart", playlistWindow->spanAt(row).startMs);
            s.setValue("lastEnd", playlistWindow->spanAt(row).endMs);
        }
        s.endGroup();
        
        s.beginGroup("WindowState");
        s.setValue("alwaysOnTop", alwaysOnTop);
        s.setValue("doubleSize", doubleSize);
        s.setValue("shadeMode", shadeMode);
        s.setValue("easyMove", easyMove);
        s.setValue("stopAfterCurrent", stopAfterCurrent);
        s.setValue("showSongNotifications", showSongNotifications);
        s.endGroup();

        s.beginGroup("Preferences");
        s.setValue("showInTray", showInTray);
        s.setValue("minimizeToTray", minimizeToTray);
        s.setValue("showTooltips", showTooltips);
        s.setValue("snapWindows", g_snapWindowsEnabled);
        s.setValue("snapDistance", g_snapDistance);
        s.setValue("playbackPriority", playbackPriorityIndex);
        s.setValue("continuePlaybackOnStartup", continuePlaybackOnStartup);
        s.setValue("fadeOnStopPause", fadeOnStopPause);
        s.setValue("crossfade", crossfadeOn);
        s.setValue("crossfadeSeconds", crossfadeSeconds);
        s.setValue("saFalloffSpeed", saFalloffSpeed);
        s.setValue("saPeakFalloffSpeed", saPeakFalloffSpeed);
        s.setValue("showPeakDots", showPeakDots);
        s.endGroup();

        eqWindow->saveSettings(s);
        playlistWindow->saveSettings(s);
        if (videoWindow)
            videoWindow->saveSettings(s);
        if (hotkeys)
            hotkeys->save(s);

        s.sync();
    }
    
    void loadAllSettings() {
        QString path = configPath();
        if (!QFile::exists(path)) return;
        
        QSettings s(path, QSettings::IniFormat);
        readSettings(s);
    }

    void readSettings(QSettings &s) {
        s.beginGroup("MainWindow");
        if (s.contains("x")) {
            QPoint p(s.value("x").toInt(), s.value("y").toInt());
            if (QGuiApplication::screenAt(p)) move(p);  // skip off-screen (e.g. saved under Wayland)
        }
        s.endGroup();
        
        s.beginGroup("Playback");
        volume = s.value("volume", 200).toInt();
        balance = s.value("balance", 0).toInt();
        applyVolume();
        shuffleOn = s.value("shuffle", false).toBool();
        repeatOn = s.value("repeat", false).toBool();
        repeatTrack = s.value("repeatTrack", false).toBool();
        eqBtnOn = s.value("eqVisible", false).toBool();
        plBtnOn = s.value("plVisible", true).toBool();  // Show playlist by default for testing
        visMode = s.value("visMode", 1).toInt();
        showRemainingTime = s.value("showRemainingTime", false).toBool();
        int restoredRow = s.value("lastRow", -1).toInt();
        const auto restoredStart = s.value("lastStart", 0).toLongLong();
        const auto restoredEnd = s.value("lastEnd", -1).toLongLong();
        QString lastFile = s.value("lastFile").toString();
        if (!lastFile.isEmpty() && QFile::exists(lastFile)) {
            currentFile = lastFile;
        }
        s.endGroup();
        
        s.beginGroup("WindowState");
        alwaysOnTop = s.value("alwaysOnTop", false).toBool();
        doubleSize = s.value("doubleSize", false).toBool();
        shadeMode = s.value("shadeMode", false).toBool();
        easyMove = s.value("easyMove", false).toBool();
        applyWindowSize();
        stopAfterCurrent = s.value("stopAfterCurrent", false).toBool();
        showSongNotifications = s.value("showSongNotifications", true).toBool();
        if (alwaysOnTop)
            waSetStayOnTop(this, true);
        s.endGroup();

        s.beginGroup("Preferences");
        setShowInTray(s.value("showInTray", true).toBool());
        minimizeToTray = s.value("minimizeToTray", false).toBool();
        showTooltips = s.value("showTooltips", true).toBool();
        g_snapWindowsEnabled = s.value("snapWindows", true).toBool();
        g_snapDistance = s.value("snapDistance", 25).toInt();
        playbackPriorityIndex = s.value("playbackPriority", 3).toInt();
        applyPlaybackPriority();
        continuePlaybackOnStartup = s.value("continuePlaybackOnStartup", false).toBool();
        fadeOnStopPause = s.value("fadeOnStopPause", false).toBool();
        crossfadeOn = s.value("crossfade", false).toBool();
        crossfadeSeconds = qBound(0, s.value("crossfadeSeconds", 3).toInt(), 10);
        saFalloffSpeed = s.value("saFalloffSpeed", 1).toInt();
        saPeakFalloffSpeed = s.value("saPeakFalloffSpeed", 1).toInt();
        showPeakDots = s.value("showPeakDots", true).toBool();
        s.endGroup();

#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
        // A saved spectrum mode would sit on screen with no samples behind it.
        visMode = 0;
#endif

        eqWindow->loadSettings(s);
        playlistWindow->loadSettings(s);
        if (videoWindow)
            videoWindow->loadSettings(s);
        if (hotkeys) {
            hotkeys->load(s);
            hotkeys->apply();
        }
        // Select the last-played song so Play/Next continue from it.
        auto matches = [&](int row) {
            const auto span = playlistWindow->spanAt(row);
            return row >= 0 && playlistWindow->trackAt(row) == currentFile &&
                   span.startMs == restoredStart && span.endMs == restoredEnd;
        };
        if (!matches(restoredRow)) {
            restoredRow = playlistWindow->allTracks().indexOf(currentFile);
            for (int i = 0; i < playlistWindow->trackCount(); ++i) {
                if (matches(i)) { restoredRow = i; break; }
            }
        }
        playlistWindow->setCurrentTrackIndex(restoredRow);

        if (continuePlaybackOnStartup && !currentFile.isEmpty() && QFile::exists(currentFile)) {
            playTrack(currentFile);
        }
        
        // Classic layout: force-dock EQ under main, playlist to the right, and
        // mark them snapped so followMain works when the main window is dragged.
        eqWindow->dockBelowMain();
        playlistWindow->dockRightOfMain();
        
        update();
    }

    // Restore visibility only after main() has resolved the saved skin.
    // Mapping classic tools even briefly can leave blank windows on X11.
    void showPlayer() {
        show();
        syncStandalonePanels();
        reflowDockedWindows();
    }

private:
    QMediaPlayer *player = nullptr;
    WAudioOutput *audioOutput;
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QAudioBufferOutput *audioBufferOutput;
#endif
    QMediaPlayer *nextPlayer = nullptr;  // Preload next track for gapless playback
    WAudioOutput *nextAudioOutput;
    bool usingNextPlayer;  // Track which player is active
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    Mpris2PlayerAdaptor *mprisPlayer = nullptr;
#endif
    
    // Real EQ DSP processing (ported from Windows eq10dsp.cpp / In.cpp)
    // Audio flow: QMediaPlayer → QAudioBufferOutput → EQ10 DSP → QAudioSink
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    QAudioSink *audioSink = nullptr;
    QIODevice *audioSinkDevice = nullptr;
#endif
    Chiptune::Player *chiptunePlayer = nullptr;
    bool chiptuneActive = false;
    eq10_t chiptuneEqState[2] = {};
    int chiptuneEqSampleRate = 0;
    bool chiptuneEqReady = false;
    eq10_t eqState[2];     // EQ filter state per channel (stereo max)
    int eqSampleRate = 0;  // Current configured sample rate
    int eqChannels = 0;    // Current configured channel count
    bool eqDspActive = false; // Direct output is muted; samples go through QAudioSink
    bool eqFiltersReady = false; // eq10_setup has run for the current rate
    QVector<float> eqDspFloatBuf;  // Pre-allocated input buffer (resized on format change)
    QVector<float> eqDspOutBuf;    // Pre-allocated output buffer (resized on format change)
    QByteArray eqSinkPending;      // Tail of a short QAudioSink write, replayed next callback
    QTimer *timer = nullptr;
    QTimer *scrollTimer = nullptr;
    QString currentFile;
    QString activeSkinPath;
    QNetworkAccessManager *networkManager = nullptr;
    QNetworkReply *streamReply = nullptr;
    QUrl pendingStreamUrl;
    // Bumped on every new play request. DNS and playlist callbacks captured an
    // older value must not start or replace the track the user has since chosen.
    quint64 playbackGeneration = 0;
    // Set for the whole destructor so a nested status or DNS event cannot
    // start another FFmpeg open while the players are being drained.
    bool retiring = false;
    bool streamViaReplyActive = false;
    bool streamDirectFallbackTried = false;
    QPoint dragPosition;
    bool isDragging;
    int volume;  // 0-255 like original
    int hoveredButton;
    int pressedButton;
    bool shuffleOn, repeatOn, eqBtnOn, plBtnOn;
    bool repeatTrack; // repeat-one mode (like Windows "manual playlist advance")
    bool stopAfterCurrent; // stop after current track finishes (like Windows g_stopaftercur)
    bool isDraggingVolume, isDraggingPos, isDraggingBalance;
    int scrollOffset;
    int balance; // -127 (left) to +127 (right), 0 = center (matches Windows pan127)
    int savedMuteVolume = 200; // Volume saved before mute (was static local, now proper member)
    bool doubleSize;   // 2x scaling mode (like Windows config_dsize)
    bool shadeMode;    // compact shade mode (like Windows config_windowshade)
    bool alwaysOnTop;  // always on top (like Windows config_aot)
    bool showSongNotifications = true; // show desktop notification on song change

    // Preferences (Preferences dialog) - see applyPreferenceChange()
    bool showInTray = true;
    bool minimizeToTray = false;
    bool showTooltips = true;
    int playbackPriorityIndex = 3;   // combo index: 0=Idle .. 5=Highest, 3=Normal
    bool continuePlaybackOnStartup = false;
    bool fadeOnStopPause = false;
    bool easyMove = false;
    GlobalHotkeys *hotkeys = nullptr;
    QIODevice *cdPcm = nullptr;
    QVector<qint64> discChaptersMs;
    bool discChapterNav = false;
    bool playingVideoFile = false;
    bool discErrorShown = false;

    void releaseCdPcm() {
        if (!cdPcm)
            return;
        cdPcm->close();
        delete cdPcm;
        cdPcm = nullptr;
    }

    bool seekDiscChapter(int direction) {
        if (!discChapterNav || !player || discChaptersMs.size() < 2)
            return false;
        const qint64 pos = player->position();
        int current = 0;
        for (int i = 0; i < discChaptersMs.size(); ++i) {
            if (discChaptersMs[i] <= pos + 400)
                current = i;
        }
        const int next = current + direction;
        if (next < 0 || next >= discChaptersMs.size())
            return false;
        player->setPosition(discChaptersMs[next]);
        return true;
    }

    QString pickOpticalDrive(const QString &title) {
        const QList<OpticalDrive> drives = opticalDrives();
        if (drives.isEmpty()) {
            QMessageBox::information(this, title, "No optical drive was found.");
            return QString();
        }
        if (drives.size() == 1)
            return drives[0].device;
        QStringList labels;
        for (const OpticalDrive &drive : drives)
            labels << drive.device;
        bool ok = false;
        const QString choice = QInputDialog::getItem(this, title, "Drive:", labels, 0, false, &ok);
        if (!ok)
            return QString();
        return choice;
    }

    void enqueueDiscRows(const QList<DiscPlaylistRow> &rows) {
        if (!playlistWindow || rows.isEmpty())
            return;
        const int first = playlistWindow->trackCount();
        for (const DiscPlaylistRow &row : rows)
            playlistWindow->addTrack(row.location);
        playlistWindow->setCurrentTrackIndex(first);
        playTrack(playlistWindow->trackAt(first));
    }

    void startDisc(DiscKind kind) {
        const DiscSupport support = discSupport();
        const QString title = kind == DiscKind::AudioCd ? QStringLiteral("Play Audio CD")
                            : kind == DiscKind::Dvd ? QStringLiteral("Play DVD")
                                                    : QStringLiteral("Play Blu-ray");
        if ((kind == DiscKind::AudioCd && !support.audioCd) ||
            (kind == DiscKind::Dvd && !support.dvd) ||
            (kind == DiscKind::BluRay && !support.bluray))
            return;
        const QString device = pickOpticalDrive(title);
        if (device.isEmpty())
            return;
        if (kind == DiscKind::AudioCd) {
            const AudioCdDisc cd = readAudioCd(device);
            if (!cd.ok) {
                QMessageBox::warning(this, title, cd.message);
                return;
            }
            const QList<DiscPlaylistRow> rows = playlistFromAudioCd(device, cd.tracks);
            if (rows.isEmpty()) {
                QMessageBox::warning(this, title, "This disc has no audio tracks.");
                return;
            }
            enqueueDiscRows(rows);
            return;
        }
        const VideoDisc video = openVideoDisc(kind, device);
        if (!video.ok) {
            QMessageBox::warning(this, title, video.message);
            return;
        }
        DiscPlaylistRow row;
        QUrl url;
        url.setScheme(kind == DiscKind::BluRay ? QStringLiteral("bluray") : QStringLiteral("dvd"));
        url.setHost(QStringLiteral("local"));
        QUrlQuery query;
        query.addQueryItem(QStringLiteral("dev"), device);
        query.addQueryItem(QStringLiteral("title"), video.label);
        query.addQueryItem(QStringLiteral("play"), video.backendUrl);
        url.setQuery(query);
        row.location = url.toString(QUrl::FullyEncoded);
        row.label = video.label;
        discChaptersMs = video.chaptersMs;
        discChapterNav = video.chaptersMs.size() > 1;
        enqueueDiscRows({row});
    }

    void playDiscLocation(const QString &location) {
        if (playlistWindow)
            playlistWindow->notePlayingTrack(location);
        currentFile = location;
        playingVideoFile = false;
        discErrorShown = false;
        mediaBitrate = 0;
        mediaSampleRate = 0;
        mediaChannels = 0;
        activeCueStartMs = 0;
        activeCueEndMs = -1;
        cueSeekPending = false;
        cueAtEnd = false;
        metaTitle = discLocationLabel(location);
        if (isCdTrackLocation(location)) {
            discChapterNav = false;
            discChaptersMs.clear();
            const CdTrackRef ref = parseCdTrackUrl(location);
            if (!ref.ok) {
                QMessageBox::warning(this, "Play Audio CD", "This CD track entry is incomplete.");
                return;
            }
            mediaBitrate = 1411;
            mediaSampleRate = 44100;
            mediaChannels = 2;
            if (player)
                waSetSource(player, QUrl());
            releaseCdPcm();
            if (cdPrefersCddaUri(ref.device)) {
                waSetSource(player, QUrl(QStringLiteral("cdda://%1").arg(ref.track)));
            } else {
                QString error;
                QIODevice *stream = openCdPcmStream(ref.device, ref.startLsn, ref.lengthLsn, &error);
                if (!stream) {
                    QMessageBox::warning(this, "Play Audio CD",
                        error.isEmpty() ? QStringLiteral("Could not read this CD track.") : error);
                    return;
                }
                cdPcm = stream;
                waSetNetworkStream(player, cdPcm, QUrl(QStringLiteral("cdtrack://audio.wav")));
            }
            player->play();
            updateTrayTooltip();
            update();
            return;
        }
        if (player)
            waSetSource(player, QUrl());
        releaseCdPcm();
        QString backend = QUrlQuery(QUrl(location)).queryItemValue(QStringLiteral("play"), QUrl::FullyDecoded);
        if (discChaptersMs.isEmpty()) {
            const VideoDisc video = openVideoDisc(videoDiscKind(location), queryDevice(location));
            if (!video.ok) {
                discChapterNav = false;
                QMessageBox::warning(this, "Disc", video.message);
                return;
            }
            discChaptersMs = video.chaptersMs;
            if (!video.label.isEmpty())
                metaTitle = video.label;
            if (!video.backendUrl.isEmpty())
                backend = video.backendUrl;
        }
        discChapterNav = discChaptersMs.size() > 1;
        if (backend.isEmpty()) {
            QMessageBox::warning(this, "Disc", "This disc entry has no playback URL.");
            return;
        }
        waSetSource(player, QUrl(backend));
        player->play();
        if (videoWindow) {
            videoWindow->setHasVideo(true);
            videoWindow->show();
            videoWindow->raise();
        }
        updateTrayTooltip();
        update();
    }

    static QString queryDevice(const QString &location) {
        return QUrlQuery(QUrl(location)).queryItemValue(QStringLiteral("dev"), QUrl::FullyDecoded);
    }

    void handleGlobalHotkey(int action) {
        switch (action) {
        case GlobalHotkeys::PlayPause:
            if (currentPlaybackState() == QMediaPlayer::PlayingState)
                pausePlayback();
            else
                playOrResume(false);
            break;
        case GlobalHotkeys::Stop:
            if (player)
                stopPlayback();
            break;
        case GlobalHotkeys::Next:
            playNext();
            break;
        case GlobalHotkeys::Prev:
            playPrevious();
            break;
        case GlobalHotkeys::VolumeUp:
            volume = qMin(255, volume + 10);
            applyVolume();
            update();
            break;
        case GlobalHotkeys::VolumeDown:
            volume = qMax(0, volume - 10);
            applyVolume();
            update();
            break;
        case GlobalHotkeys::ShowHide:
            if (isVisible())
                hide();
            else {
                show();
                raise();
            }
            break;
        default:
            break;
        }
    }
    qint64 activeCueStartMs = 0;
    qint64 activeCueEndMs = -1;
    bool cueSeekPending = false;
    bool cueAtEnd = false;
    bool crossfadeOn = false;
    int crossfadeSeconds = 3;
    bool crossfadeActive = false;
    float crossfadeOutGain = 1.f;
    int saFalloffSpeed = 1;          // 0=Slow, 1=Medium, 2=Fast, 3=Fastest
    int saPeakFalloffSpeed = 1;
    bool showPeakDots = true;

    // Visualization state
    int visMode;  // 0=off, 1=spectrum analyzer, 2=oscilloscope (matches Windows config_sa)
    static constexpr int spectrumBands = 19;
    int saBarHeight[spectrumBands];       // Current bar heights (0-15) for smooth fall-off
    float saBarFalloffAccum[spectrumBands]; // Fractional carry for saFalloffSpeed-scaled bar decay
    int saPeakHeight[spectrumBands];      // Peak dot positions
    float saPeakVel[spectrumBands];       // Peak dot fall velocity
    float spectrumData[spectrumBands]; // Logarithmic FFT bands (0.0-1.0)
    float oscData[75];         // Oscilloscope samples (-1.0 to 1.0)
    
    // Media info for kbps/khz/mono-stereo display
    int mediaBitrate = 0;    // in kbps
    int mediaSampleRate = 0; // in kHz (e.g. 44)
    int mediaChannels = 0;   // 1=mono, 2=stereo
    bool showRemainingTime = false; // Toggle elapsed/remaining time display
    QString metaTitle;              // Song title from metadata (Artist - Title)
    
    // VU meter data (matches Windows vis_VU)
    float vuData[2];   // RMS levels for L/R channels (0.0 - 1.0)
    
    // Easter egg state
    char eggStr[9];
    int eggStat;
    
    // System tray icon (matches Windows SYSTRAY.cpp)
    QSystemTrayIcon *trayIcon = nullptr;
    QMenu *trayMenu = nullptr;
    
    PlaylistWindow *playlistWindow;
    EqualizerWindow *eqWindow;
    VideoWindow *videoWindow = nullptr;
    MilkdropWindow *milkdropWindow = nullptr;
    MediaLibraryWindow *mediaLibraryWindow = nullptr;
    
    // Track child window visibility for minimize/restore grouping
    bool wasPlaylistVisible = false;
    bool wasEqVisible = false;
    bool wasVideoVisible = false;
    bool wasMilkdropVisible = false;
    bool wasMediaLibVisible = false;
    
    // Modern skin engine (Winamp 5 XML-based skins)
    ModernSkinEngine modernSkin;
    InlineAvs inlineAvs{this};
    bool isModernSkin = false;
    int inlineFirst = 0, inlinePlaying = -1;
    int modernHovered = -1;  // hovered button index for modern skin
    int modernPressed = -1;  // pressed button index
    qint64 seekDragPos = -1;   // target while dragging a seek bar; seek happens on release
    
    void openMilkdrop() {
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
        QMessageBox::information(this, "Milkdrop",
            QString("This build uses Qt %1 and cannot tap playback audio. "
                    "Milkdrop will open, but it will not react to the music until Qt 6.8 or newer.")
                .arg(QLatin1String(QT_VERSION_STR)));
#endif
        if (milkdropWindow) {
            milkdropWindow->raise();
            milkdropWindow->activateWindow();
            return;
        }
        milkdropWindow = new MilkdropWindow();
        connect(milkdropWindow, &QObject::destroyed, this, [this]() {
            milkdropWindow = nullptr;
        });
        connect(milkdropWindow, &MilkdropWindow::fullscreenChanged, this, [this](bool fs) {
                if (fs) {
                    // Hide all Winamp windows when Milkdrop goes fullscreen
                    eqWasVisible = eqWindow && eqWindow->isVisible();
                    plWasVisible = playlistWindow && playlistWindow->isVisible();
                    mainWasVisible = isVisible();
                    if (eqWindow) eqWindow->hide();
                    if (playlistWindow) playlistWindow->hide();
                    hide();
                } else {
                    // Restore windows when exiting fullscreen
                    if (mainWasVisible) show();
                    if (eqWasVisible && eqWindow && !modernSkin.layout.hasEq) eqWindow->show();
                    if (plWasVisible && playlistWindow && !modernSkin.layout.hasPlaylist) playlistWindow->show();
                }
            });
        milkdropWindow->show();
        milkdropWindow->raise();
        milkdropWindow->activateWindow();
    }
    bool eqWasVisible = false;
    bool plWasVisible = false;
    bool mainWasVisible = true;
    
    void setupSystemTray() {
        if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
        if (trayIcon) return; // already set up

        trayIcon = new QSystemTrayIcon(this);
        QIcon icon = windowIcon();
        if (icon.isNull()) icon = QIcon::fromTheme("audio-headphones");
        if (icon.isNull()) icon = QApplication::style()->standardIcon(QStyle::SP_MediaPlay);
        trayIcon->setIcon(icon);
        trayIcon->setToolTip(QString::fromUtf8(kWinampWindowTitle));
        
        trayMenu = new QMenu(this);
        trayMenu->addAction("Winamp", this, [this]() {
            show();
            raise();
            activateWindow();
        });
        trayMenu->addSeparator();
        trayMenu->addAction("Previous Track", this, [this]() { playPrevious(); });
        QAction *playPauseAction = trayMenu->addAction("Play", this, [this]() {
            if (currentPlaybackState() == QMediaPlayer::PlayingState) {
                pausePlayback();
            } else if (currentPlaybackState() == QMediaPlayer::PausedState) {
                playOrResume(false);
            } else if (playlistWindow && playlistWindow->trackCount() > 0) {
                playlistWindow->playCurrentTrack();
            }
        });
        Q_UNUSED(playPauseAction);
        trayMenu->addAction("Stop", this, [this]() { stopPlayback(); update(); });
        trayMenu->addAction("Next Track", this, [this]() {
            if (playlistWindow) playNext();
        });
        trayMenu->addSeparator();
        trayMenu->addAction("Open File...", this, [this]() { openFile(); });
        trayMenu->addSeparator();
        trayMenu->addAction("Exit", qApp, &QApplication::quit);
        
        trayIcon->setContextMenu(trayMenu);
        
        connect(trayIcon, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
            if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) {
                if (isVisible()) {
                    hide();
                    if (eqWindow) eqWindow->hide();
                    if (playlistWindow) playlistWindow->hide();
                } else {
                    show();
                    raise();
                    activateWindow();
                    if (eqBtnOn && eqWindow && !modernSkin.layout.hasEq) eqWindow->show();
                    if (plBtnOn && playlistWindow && !modernSkin.layout.hasPlaylist) playlistWindow->show();
                }
            }
        });
        
        trayIcon->show();
    }

    // Preferences > Setup > "Show in system tray" toggle. Tears the icon fully down when
    // disabled rather than just hiding it, so re-enabling gets a clean rebuild.
    void setShowInTray(bool enabled) {
        showInTray = enabled;
        if (enabled) {
            setupSystemTray();
        } else if (trayIcon) {
            trayIcon->hide();
            delete trayIcon;
            trayIcon = nullptr;
            delete trayMenu;
            trayMenu = nullptr;
        }
    }

    // Snapshot of current settings, used to seed the Preferences dialog so its controls reflect
    // reality instead of hardcoded defaults every time it's opened.
    PreferencesInitialState buildPreferencesState() const {
        PreferencesInitialState st;
        st.alwaysOnTop = alwaysOnTop;
        st.showInTray = showInTray;
        st.minimizeToTray = minimizeToTray;
        st.showNotifications = showSongNotifications;
        st.showTooltips = showTooltips;
        st.snapWindows = g_snapWindowsEnabled;
        st.snapDistance = g_snapDistance;
        st.doubleSize = doubleSize;
        st.playbackPriority = playbackPriorityIndex;
        st.stopAfterCurrent = stopAfterCurrent;
        st.continuePlaybackOnStartup = continuePlaybackOnStartup;
        st.fadeOnStopPause = fadeOnStopPause;
        st.crossfadeOn = crossfadeOn;
        st.crossfadeSeconds = crossfadeSeconds;
        st.hotkeyNote = hotkeys ? hotkeys->availabilityNote()
                                : QStringLiteral("System-wide shortcuts are not available in this session. MPRIS media keys still work.");
        st.hotkeyEnabled.resize(GlobalHotkeys::ActionCount);
        st.hotkeySequence.resize(GlobalHotkeys::ActionCount);
        if (hotkeys) {
            for (int i = 0; i < GlobalHotkeys::ActionCount; ++i) {
                const auto binding = hotkeys->binding(static_cast<GlobalHotkeys::Action>(i));
                st.hotkeyEnabled[i] = binding.enabled;
                st.hotkeySequence[i] = binding.sequence;
            }
        }
        if (playlistWindow) {
            st.useCustomPlaylistFont = playlistWindow->customFontEnabled();
            st.playlistFontFamily = playlistWindow->fontFamily();
            st.playlistFontSize = playlistWindow->fontSize();
            st.playlistRecycleBin = playlistWindow->recycleBinEnabled();
            st.showTrackNumbers = playlistWindow->trackNumbersShown();
        }
        st.saFalloffSpeed = saFalloffSpeed;
        st.saPeakFalloffSpeed = saPeakFalloffSpeed;
        st.showPeakDots = showPeakDots;
        return st;
    }

    // Single handler for PreferencesDialog::settingChanged, connected at both places the dialog
    // is opened (Ctrl+P and the context-menu "Preferences..." item). Previously this was two
    // copy-pasted lambdas; several keys (showTray, minToTray, saFalloff, saPeakFalloff, saPeaks)
    // were emitted by the dialog but handled by neither, so toggling them silently did nothing.
    void applyPreferenceChange(const QString &key, const QVariant &value) {
        if (key == "showNotifications") {
            showSongNotifications = value.toBool();
        } else if (key == "aot") {
            onToggleAlwaysOnTop(value.toBool());
        } else if (key == "doubleSize") {
            if (value.toBool() != doubleSize) {
                onToggleDoubleSize();
            }
        } else if (key == "stopAfterCurrent") {
            stopAfterCurrent = value.toBool();
        } else if (key == "showTray") {
            setShowInTray(value.toBool());
        } else if (key == "minToTray") {
            minimizeToTray = value.toBool();
        } else if (key == "showTooltips") {
            showTooltips = value.toBool();
            if (!showTooltips) QToolTip::hideText();
        } else if (key == "snapWindows") {
            g_snapWindowsEnabled = value.toBool();
        } else if (key == "snapDistance") {
            g_snapDistance = value.toInt();
        } else if (key == "playbackPriority") {
            playbackPriorityIndex = value.toInt();
            applyPlaybackPriority();
        } else if (key == "continuePlaybackOnStartup") {
            continuePlaybackOnStartup = value.toBool();
        } else if (key == "fadeOnStopPause") {
            fadeOnStopPause = value.toBool();
        } else if (key == "crossfade") {
            crossfadeOn = value.toBool();
            if (!crossfadeOn)
                cancelCrossfade();
        } else if (key == "crossfadeSeconds") {
            crossfadeSeconds = qBound(0, value.toInt(), 10);
        } else if (key.startsWith(QLatin1String("hotkey:")) && hotkeys) {
            const QStringList bits = key.split(':');
            if (bits.size() == 3) {
                for (int i = 0; i < GlobalHotkeys::ActionCount; ++i) {
                    if (GlobalHotkeys::actionId(static_cast<GlobalHotkeys::Action>(i)) != bits[1])
                        continue;
                    auto binding = hotkeys->binding(static_cast<GlobalHotkeys::Action>(i));
                    if (bits[2] == QLatin1String("enabled"))
                        binding.enabled = value.toBool();
                    else if (bits[2] == QLatin1String("sequence"))
                        binding.sequence = value.toString();
                    hotkeys->setBinding(static_cast<GlobalHotkeys::Action>(i), binding.enabled, binding.sequence);
                    hotkeys->apply();
                }
            }
        } else if (key == "saFalloff") {
            saFalloffSpeed = value.toInt();
        } else if (key == "saPeakFalloff") {
            saPeakFalloffSpeed = value.toInt();
        } else if (key == "saPeaks") {
            showPeakDots = value.toBool();
        } else if (key == "useCustomPlaylistFont") {
            if (playlistWindow) playlistWindow->setUseCustomFont(value.toBool());
        } else if (key == "playlistFontFamily") {
            if (playlistWindow) playlistWindow->setPlaylistFontFamily(value.toString());
        } else if (key == "playlistFontSize") {
            if (playlistWindow) playlistWindow->setPlaylistFontSizeOnly(value.toInt());
        } else if (key == "playlistRecycleBin") {
            if (playlistWindow) playlistWindow->setRecycleBinEnabled(value.toBool());
        } else if (key == "showTrackNumbers") {
            if (playlistWindow) playlistWindow->setShowTrackNumbers(value.toBool());
        }
    }

    void updateTrayTooltip() {
        if (!trayIcon) return;
        QString tip = "Winamp";
        if (!metaTitle.isEmpty()) {
            tip = metaTitle;
        } else if (!currentFile.isEmpty()) {
            tip = QFileInfo(currentFile).completeBaseName();
        }
        // Tray tooltip is limited to 127 chars on most platforms
        if (tip.length() > 120) tip = tip.left(117) + "...";
        trayIcon->setToolTip(tip);
    }
    
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        int x = skinPos(event).x();
        int y = skinPos(event).y();
        // Double-click on visualization area opens Milkdrop
        if (x >= 27 && x < 99 && y >= 40 && y < 61) {
            openMilkdrop();
            return;
        }
        // Double-click on the title bar (not its buttons, or the shade bar's
        // transport/seek controls) toggles windowshade, like Winamp.
        if (!isModernSkin && y < 14 && x < 244 && getButtonAt(x, y) < 0
            && !(shadeMode && x >= 226)) {
            onToggleShadeMode();
            return;
        }
        QWidget::mouseDoubleClickEvent(event);
    }
};
