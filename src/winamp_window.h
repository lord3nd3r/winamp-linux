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
#include "playlist.h"
#include "cue_sheet.h"
#include "disc.h"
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
        memset(saBarHeight, 0, sizeof(saBarHeight));
        memset(saBarFalloffAccum, 0, sizeof(saBarFalloffAccum));
        memset(saPeakHeight, 0, sizeof(saPeakHeight));
        memset(saPeakVel, 0, sizeof(saPeakVel));
        memset(spectrumData, 0, sizeof(spectrumData));
        memset(oscData, 0, sizeof(oscData));
        memset(vuData, 0, sizeof(vuData));
        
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
        
        // System tray icon (matches Windows SYSTRAY.cpp)
        setupSystemTray();
        
        // MPRIS2 D-Bus integration — Linux desktop media keys and remote control
        // (equivalent to Windows global hotkeys + WM_COMMAND remote control)
#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        new Mpris2RootAdaptor(this);
        mprisPlayer = new Mpris2PlayerAdaptor(player, audioOutput, this);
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
            if (player) player->stop();
            update();
        });
        connect(videoWindow, &VideoWindow::previousRequested, this, [this] { playPrevious(); });
        connect(videoWindow, &VideoWindow::nextRequested, this, [this] { playNext(); });
        connect(videoWindow, &VideoWindow::closeRequested, this, [this] {
            playingVideoFile = false;
            discChapterNav = false;
            if (player)
                player->stop();
            update();
        });
        connect(videoWindow, &VideoWindow::videoOutputLost, this, [this] { reattachVideoOutput(); });
        
        // Create media library window (hidden by default)
        mediaLibraryWindow = new MediaLibraryWindow(this);
        mediaLibraryWindow->hide();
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
                
                // Add audio files
                QStringList filters;
                filters << "*.mp3" << "*.flac" << "*.ogg" << "*.wav" << "*.m4a" 
                       << "*.aac" << "*.wma" << "*.opus" << "*.mp4" << "*.avi" 
                       << "*.mkv" << "*.mov" << "*.webm";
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
                if (eqBtnOn) eqWindow->show();
                if (plBtnOn) playlistWindow->show();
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
        const QString beside = matchingCueForAudio(file);
        if (!beside.isEmpty()) {
            openCueSheet(beside);
            return;
        }
        const quint64 generation = ++playbackGeneration;
        if (isPlaylistPath(file)) {
            resolveLocalPlaylistFile(file, 0, generation, std::make_shared<bool>(false));
            return;
        }
        streamViaReplyActive = false;
        streamDirectFallbackTried = false;
        pendingStreamUrl = QUrl();
        cleanupNetworkStream();
        currentFile = file;
        routeVideoWindow(file);
        waSetSource(player, QUrl::fromLocalFile(file));
        player->play();
        // A drop or bookmark must not keep the previous track's preloaded
        // successor. If this file is already in the playlist, follow that
        // row; otherwise drop the idle player.
        if (playlistWindow) {
            const int idx = playlistWindow->allTracks().indexOf(file);
            if (idx >= 0) {
                playlistWindow->setCurrentTrackIndex(idx);
                playlistWindow->notePlayingTrack(file);
                preloadNextTrack();
            } else if (nextPlayer) {
                waSetSource(nextPlayer, QUrl());
                playlistWindow->notePlayingTrack(QString());
            }
        } else if (nextPlayer) {
            waSetSource(nextPlayer, QUrl());
        }
    }

    void playUrl(const QString &url) {
        if (retiring || url.isEmpty())
            return;
        const quint64 generation = ++playbackGeneration;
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
            kAudioFileFilter);
        if (!file.isEmpty()) {
            playFile(file);
            RecentFilesManager::instance().addFile(file);
        }
    }

    // Public accessors for main() CLI argument handling
    QMediaPlayer *getPlayer() { return player; }
    PlaylistWindow *getPlaylistWindow() { return playlistWindow; }

    // Seek bar thumb position: follows the mouse while dragging, else the player.
    // Length and position of the current cue range, or the whole file when
    // the row is not a cue track. seekDragPos is stored in that same range.
    qint64 trackLengthMs() const {
        if (!player)
            return 0;
        const qint64 fileEnd = activeCueEndMs >= 0 ? activeCueEndMs : player->duration();
        return qMax(qint64(0), fileEnd - activeCueStartMs);
    }
    bool cueEndReached(qint64 position) const {
        return activeCueEndMs >= 0 && position >= activeCueEndMs;
    }
    qint64 shownPosition() const {
        if (seekDragPos >= 0)
            return seekDragPos;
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
        if (seekDragPos >= 0 && player)
            player->setPosition(activeCueStartMs + seekDragPos);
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

    // Play button: resume/continue the current song, loading it first if nothing
    // is queued yet (e.g. the last-played song restored from settings).
    void playOrResume() {
        if (currentFile.isEmpty()) openFile();
        else if (waSource(player).isEmpty()) playTrack(currentFile);
        else player->play();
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
    const float *tuiSpectrum() const { return spectrumData; }   // 75 FFT bands, 0.0-1.0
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

        // Check if this is a modern (XML-based) skin
        if (isModernSkinDir(loadPath)) {
            qWarning() << "Modern skin support is disabled because it can break the UI. Falling back to classic skin.";
            isModernSkin = false;
            g_isModernSkin = false;
            g_modernSkin = nullptr;
            QString fallbackSkin = QDir::homePath() + "/.winamp/skins/default";
            WinampBitmaps::instance().loadAll(fallbackSkin);
            g_plColors = parsePleditTxt(fallbackSkin);
            QString appDir = QCoreApplication::applicationDirPath();
            QStringList fallbacks = winampSkinAndResourcePaths(appDir);
            for (const QString &fb : fallbacks) {
                QDir d(fb);
                if (d.exists())
                    WinampBitmaps::instance().loadMissing(d.absolutePath());
            }

            // Restore classic fixed size so the UI stays in a known-good layout.
            applyWindowSize();
        } else {
            // Classic skin
            isModernSkin = false;
            g_isModernSkin = false;
            g_modernSkin = nullptr;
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
        if (g_isModernSkin) {
            // Modern EQ: match main window width (354), height=18+89+6=113
            eqWindow->setMinimumSize(0, 0);
            eqWindow->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            eqWindow->setFixedSize(354, 113);
            // Match playlist width to main window
            playlistWindow->setMinimumSize(275, 116);
            playlistWindow->resize(354, playlistWindow->height());
        } else {
            eqWindow->setFixedSize(275, 116);
        }
        eqWindow->update();
        if (videoWindow)
            videoWindow->update();

        QSettings s(configPath(), QSettings::IniFormat);
        activeSkinPath = source;
        s.setValue("skin", source);
    }

    void setActiveSkinPath(const QString &path) { activeSkinPath = path; }

public:
    // ================================================================
    // Modern Skin Rendering — player.main layout from Winamp Modern
    // ================================================================
    
    // Modern button definitions: index → rect + bitmap IDs + action
    // Button indices: 0=Prev, 1=Play, 2=Pause, 3=Stop, 4=Next,
    // 5=Eject, 6=PL, 7=ML, 8=Mute, 9=Repeat, 10=Shuffle,
    // 11=Minimize, 12=Close
    static constexpr int MB_PREV = 0, MB_PLAY = 1, MB_PAUSE = 2, MB_STOP = 3, MB_NEXT = 4;
    static constexpr int MB_EJECT = 5, MB_PL = 6, MB_ML = 7, MB_MUTE = 8;
    static constexpr int MB_REPEAT = 9, MB_SHUFFLE = 10;
    static constexpr int MB_MINIMIZE = 11, MB_CLOSE = 12;
    static constexpr int MB_COUNT = 13;
    static constexpr int MODERN_TH = 18; // titlebar height
    
    QRect modernButtonRect(int idx) const {
        int W = width();
        int py = MODERN_TH; // player.main y offset
        
        switch (idx) {
            // Playback buttons (in player.main, group offset x=4, y=93)
            case MB_PREV:  return QRect(4, py + 93, 30, 26);
            case MB_PLAY:  return QRect(34, py + 93, 30, 29);
            case MB_PAUSE: return QRect(64, py + 93, 30, 29);
            case MB_STOP:  return QRect(94, py + 93, 30, 29);
            case MB_NEXT:  return QRect(124, py + 93, 30, 26);
            // Right-side buttons (relatx=1)
            case MB_EJECT: return QRect(W - 86, py + 75, 19, 13);
            case MB_PL:    return QRect(W - 60, py + 75, 22, 13);
            case MB_ML:    return QRect(W - 34, py + 75, 22, 13);
            case MB_MUTE:  return QRect(164, py + 104, 15, 15);
            case MB_REPEAT:  return QRect(W - 40, py + 22, 20, 15);
            case MB_SHUFFLE: return QRect(W - 40, py + 45, 20, 15);
            // Titlebar buttons (no py offset)
            case MB_MINIMIZE: return QRect(W - 41, 4, 11, 10);
            case MB_CLOSE:    return QRect(W - 17, 4, 11, 10);
            default: return QRect();
        }
    }
    
    int modernGetButtonAt(int x, int y) const {
        for (int i = 0; i < MB_COUNT; i++) {
            if (modernButtonRect(i).contains(x, y))
                return i;
        }
        return -1;
    }
    
    QRect modernSeekRect() const {
        int W = width();
        int py = MODERN_TH;
        return QRect(6, py + 75, W - 106, 13);
    }
    
    QRect modernVolumeRect() const {
        int py = MODERN_TH;
        return QRect(183, py + 110, 86, 13);
    }
    
    void paintModern(QPainter &p) {
        int W = width();
        int H = height();
        
        // ---- Fill background with base texture ----
        QPixmap baseTex = modernSkin.getBitmap("wasabi.frame.basetexture");
        if (!baseTex.isNull()) {
            for (int ty = 0; ty < H; ty += baseTex.height())
                for (int tx = 0; tx < W; tx += baseTex.width())
                    p.drawPixmap(tx, ty, baseTex);
        } else {
            p.fillRect(0, 0, W, H, QColor(43, 45, 61));
        }
        
        // ---- Titlebar (18px) ----
        QPixmap tbLeft = modernSkin.getBitmap("wasabi.frame.top.left");
        QPixmap tbCenter = modernSkin.getBitmap("wasabi.frame.top");
        QPixmap tbRight = modernSkin.getBitmap("wasabi.frame.top.right");
        
        if (!tbLeft.isNull()) p.drawPixmap(0, 0, tbLeft);
        if (!tbCenter.isNull()) {
            for (int tx = 10; tx < W - 10; tx += tbCenter.width()) {
                int tw = qMin(tbCenter.width(), W - 10 - tx);
                p.drawPixmap(tx, 0, tbCenter, 0, 0, tw, MODERN_TH);
            }
        }
        if (!tbRight.isNull()) p.drawPixmap(W - 10, 0, tbRight);
        
        // Titlebar active/inactive text background
        QPixmap tbTextLeft = modernSkin.getBitmap(isActiveWindow() ?
            "wasabi.titlebar.left.active" : "wasabi.titlebar.left.inactive");
        QPixmap tbTextCenter = modernSkin.getBitmap(isActiveWindow() ?
            "wasabi.titlebar.center.active" : "wasabi.titlebar.center.inactive");
        QPixmap tbTextRight = modernSkin.getBitmap(isActiveWindow() ?
            "wasabi.titlebar.right.active" : "wasabi.titlebar.right.inactive");
        
        if (!tbTextLeft.isNull()) p.drawPixmap(10, 5, tbTextLeft);
        if (!tbTextCenter.isNull()) {
            for (int tx = 20; tx < W - 55; tx += tbTextCenter.width()) {
                int tw = qMin(tbTextCenter.width(), W - 55 - tx);
                p.drawPixmap(tx, 5, tbTextCenter, 0, 0, tw, tbTextCenter.height());
            }
        }
        if (!tbTextRight.isNull()) p.drawPixmap(W - 55, 5, tbTextRight);
        
        // Title text "WINAMP"
        p.setPen(QColor(200, 200, 220));
        p.setFont(QFont("Arial", 7, QFont::Bold));
        p.drawText(15, 14, "WINAMP");
        
        // Titlebar buttons
        auto drawModernBtn = [&](int idx, const QString &normalId, const QString &hId, const QString &dId) {
            QRect r = modernButtonRect(idx);
            QString id = normalId;
            if (modernPressed == idx) id = dId;
            else if (modernHovered == idx) id = hId;
            QPixmap px = modernSkin.getBitmap(id);
            if (!px.isNull()) p.drawPixmap(r.x(), r.y(), px);
        };
        
        // Button backgrounds behind titlebar buttons
        QPixmap btnBgTitle = modernSkin.getBitmap("wasabi.button.bg.title");
        if (!btnBgTitle.isNull()) {
            p.drawPixmap(W - 42, 4, btnBgTitle);
            p.drawPixmap(W - 30, 4, btnBgTitle);
            p.drawPixmap(W - 18, 4, btnBgTitle);
        }
        
        drawModernBtn(MB_MINIMIZE, "wasabi.button.minimize", "wasabi.button.minimize.hover", "wasabi.button.minimize.pressed");
        drawModernBtn(MB_CLOSE, "wasabi.button.exit", "wasabi.button.exit.hover", "wasabi.button.exit.pressed");
        
        // ---- Player Main Area (y = MODERN_TH, h = 126) ----
        int py = MODERN_TH;
        
        // Background layers: left (180px) + center (tiled) + right (90px, right-aligned)
        QPixmap bgLeft = modernSkin.getBitmap("player.main.left");
        QPixmap bgCenter = modernSkin.getBitmap("player.main.center");
        QPixmap bgRight = modernSkin.getBitmap("player.main.right");
        
        if (!bgLeft.isNull()) p.drawPixmap(0, py, bgLeft);
        if (!bgCenter.isNull()) {
            int fillW = W - 180 - 90;
            for (int tx = 180; tx < 180 + fillW; tx += bgCenter.width()) {
                int tw = qMin(bgCenter.width(), 180 + fillW - tx);
                p.drawPixmap(tx, py, bgCenter, 0, 0, tw, bgCenter.height());
            }
        }
        if (!bgRight.isNull()) p.drawPixmap(W - 90, py, bgRight);
        
        // BG2 secondary layer (y=95 within player.main)
        QPixmap bg2Left = modernSkin.getBitmap("player.main.bg2.left");
        QPixmap bg2Center = modernSkin.getBitmap("player.main.bg2.center");
        QPixmap bg2Right = modernSkin.getBitmap("player.main.bg2.right");
        
        if (!bg2Left.isNull()) p.drawPixmap(138, py + 95, bg2Left);
        if (!bg2Center.isNull()) {
            int bg2FillW = W - 288;
            for (int tx = 198; tx < 198 + bg2FillW; tx += bg2Center.width()) {
                int tw = qMin(bg2Center.width(), 198 + bg2FillW - tx);
                p.drawPixmap(tx, py + 95, bg2Center, 0, 0, tw, bg2Center.height());
            }
        }
        if (!bg2Right.isNull()) p.drawPixmap(W - 90, py + 95, bg2Right);
        
        // ---- Display area (x=5, y=3 within player.main) ----
        int dx = 5, dy = py + 3;
        int dw = W - 49; // display width (relatw=1, w=-49 in XML = parentW - 49 but parent is player.main which is full width minus the shuffle/repeat area)
        
        // Display background
        QPixmap dBgLeft = modernSkin.getBitmap("player.display.bg.left");
        QPixmap dBgCenter = modernSkin.getBitmap("player.display.bg.center");
        QPixmap dBgRight = modernSkin.getBitmap("player.display.bg.right");
        
        if (!dBgLeft.isNull()) p.drawPixmap(dx, dy, dBgLeft);
        if (!dBgCenter.isNull()) {
            for (int tx = dx + 60; tx < dx + dw - 60; tx += dBgCenter.width()) {
                int tw = qMin(dBgCenter.width(), dx + dw - 60 - tx);
                p.drawPixmap(tx, dy, dBgCenter, 0, 0, tw, dBgCenter.height());
            }
        }
        if (!dBgRight.isNull()) p.drawPixmap(dx + dw - 60, dy, dBgRight);
        
        // Display overlay (translucent effect)
        QPixmap dLeft = modernSkin.getBitmap("player.display.left");
        QPixmap dCenter = modernSkin.getBitmap("player.display.center");
        QPixmap dRight = modernSkin.getBitmap("player.display.right");
        
        if (!dLeft.isNull()) { p.setOpacity(0.05); p.drawPixmap(dx, dy, dLeft); p.setOpacity(1.0); }
        if (!dCenter.isNull()) {
            p.setOpacity(0.05);
            for (int tx = dx + 60; tx < dx + dw - 60; tx += dCenter.width()) {
                int tw = qMin(dCenter.width(), dx + dw - 60 - tx);
                p.drawPixmap(tx, dy, dCenter, 0, 0, tw, dCenter.height());
            }
            p.setOpacity(1.0);
        }
        if (!dRight.isNull()) { p.setOpacity(0.05); p.drawPixmap(dx + dw - 60, dy, dRight); p.setOpacity(1.0); }
        
        // Songticker background (y=44 within display, 19px tall)
        QPixmap stBgLeft = modernSkin.getBitmap("player.display.songticker.bg.left");
        QPixmap stBgCenter = modernSkin.getBitmap("player.display.songticker.bg.center");
        QPixmap stBgRight = modernSkin.getBitmap("player.display.songticker.bg.right");
        
        if (!stBgLeft.isNull()) p.drawPixmap(dx, dy + 44, stBgLeft);
        if (!stBgCenter.isNull()) {
            for (int tx = dx + 60; tx < dx + dw - 60; tx += stBgCenter.width()) {
                int tw = qMin(stBgCenter.width(), dx + dw - 60 - tx);
                p.drawPixmap(tx, dy + 44, stBgCenter, 0, 0, tw, stBgCenter.height());
            }
        }
        if (!stBgRight.isNull()) p.drawPixmap(dx + dw - 60, dy + 44, stBgRight);
        
        // Display left/right overlays (gradient edges)
        QPixmap dLeftOverlay = modernSkin.getBitmap("player.display.left.overlay");
        QPixmap dRightOverlay = modernSkin.getBitmap("player.display.right.overlay");
        if (!dLeftOverlay.isNull()) p.drawPixmap(dx, dy, dLeftOverlay);
        if (!dRightOverlay.isNull()) p.drawPixmap(dx + dw - 21, dy, dRightOverlay);
        
        // ---- Timer (x=20, y=16 within display) ----
        qint64 displayMs;
        if (showRemainingTime && trackLengthMs() > 0)
            displayMs = trackLengthMs() - shownPosition();
        else
            displayMs = shownPosition();
        
        int totalSec = displayMs / 1000;
        int mins = totalSec / 60;
        int secs = totalSec % 60;
        
        // Format: "MM:SS" or "-MM:SS"
        QString timeStr;
        if (showRemainingTime && trackLengthMs() > 0)
            timeStr = QString("-%1:%2").arg(mins, 2, 10, QChar('0')).arg(secs, 2, 10, QChar('0'));
        else
            timeStr = QString("%1:%2").arg(mins, 2, 10, QChar('0')).arg(secs, 2, 10, QChar('0'));
        
        modernSkin.drawBitmapText(p, "player.BIGNUM", timeStr, dx + 20, dy + 16, 78);
        
        // ---- Playback status (x=11, y=15 within display) ----
        QString statusBmp;
        if (player->playbackState() == QMediaPlayer::PlayingState)
            statusBmp = "player.status.play";
        else if (player->playbackState() == QMediaPlayer::PausedState)
            statusBmp = "player.status.pause";
        else
            statusBmp = "player.status.stop";
        QPixmap statusPx = modernSkin.getBitmap(statusBmp);
        if (!statusPx.isNull()) p.drawPixmap(dx + 11, dy + 15, statusPx);
        
        // ---- Visualization (x = dw-94, y=12 within display) ----
        QPixmap visBg = modernSkin.getBitmap("player.visualization.background");
        if (!visBg.isNull()) p.drawPixmap(dx + dw - 94, dy + 12, visBg);
        
        // Draw simple spectrum analyzer visualization
        if (visMode == 1) {
            int vx = dx + dw - 88, vy = dy + 13;
            p.setPen(Qt::NoPen);
            for (int i = 0; i < 19 && i < 75; i++) {
                int barH = (int)(spectrumData[i] * 25);
                barH = qBound(0, barH, 25);
                for (int j = 0; j < barH; j++) {
                    int intensity = 255 - j * 8;
                    p.fillRect(vx + i * 4, vy + 25 - j, 3, 1, QColor(intensity, intensity, 255));
                }
            }
        } else if (visMode == 2) {
            // Oscilloscope
            int vx = dx + dw - 88, vy = dy + 25;
            p.setPen(QColor(200, 200, 255));
            for (int i = 0; i < 71; i++) {
                int y1 = vy + (int)(oscData[i] * 12);
                int y2 = vy + (int)(oscData[i + 1] * 12);
                p.drawLine(vx + i, y1, vx + i + 1, y2);
            }
        }
        
        QPixmap visOverlay = modernSkin.getBitmap("player.visualization.overlay");
        if (!visOverlay.isNull()) p.drawPixmap(dx + dw - 99, dy + 12, visOverlay);
        
        // ---- Songticker text (x=8, y=43 within display) ----
        QString songTitle;
        if (!metaTitle.isEmpty())
            songTitle = metaTitle;
        else if (!currentFile.isEmpty())
            songTitle = QFileInfo(currentFile).completeBaseName();
        
        if (!songTitle.isEmpty()) {
            // Scrolling text using songticker font
            int stX = dx + 8, stY = dy + 43;
            int stW = dw - 16;
            p.setClipRect(stX, stY, stW, 22);
            int textW = modernSkin.measureText("player.songticker.font", songTitle);
            if (textW > stW) {
                // Scroll
                QString scrollStr = songTitle + "     " + songTitle;
                int offset = scrollOffset % (textW + modernSkin.measureText("player.songticker.font", "     "));
                modernSkin.drawBitmapText(p, "player.songticker.font", scrollStr, stX - offset, stY + 1);
            } else {
                // Center
                modernSkin.drawBitmapText(p, "player.songticker.font", songTitle, stX + (stW - textW) / 2, stY + 1);
            }
            p.setClipping(false);
        }
        
        // ---- Song info (x=96, y=17 within display) ----
        QPixmap kbps = modernSkin.getBitmap("player.songinfo.kbps");
        QPixmap khz = modernSkin.getBitmap("player.songinfo.khz");
        if (!kbps.isNull()) p.drawPixmap(dx + 96 + 7, dy + 17, kbps);
        if (!khz.isNull()) p.drawPixmap(dx + 96 + 56, dy + 17, khz);
        
        // Bitrate/frequency text
        if (mediaBitrate > 0)
            modernSkin.drawBitmapText(p, "player.songinfo.font", QString::number(mediaBitrate), dx + 96 + 27, dy + 17, 30);
        if (mediaSampleRate > 0)
            modernSkin.drawBitmapText(p, "player.songinfo.font", QString::number(mediaSampleRate), dx + 96 + 78, dy + 17, 30);
        
        // Mono/stereo indicator
        QString chBmp = "player.songinfo.none";
        if (mediaChannels >= 2) chBmp = "player.songinfo.stereo";
        else if (mediaChannels == 1) chBmp = "player.songinfo.mono";
        QPixmap chPx = modernSkin.getBitmap(chBmp);
        if (!chPx.isNull()) p.drawPixmap(dx + 96 + 7, dy + 27, chPx);
        
        // EQ on indicator
        QPixmap eqInd = modernSkin.getBitmap(eqBtnOn ? "player.songinfo.eq.on" : "player.songinfo.eq.off");
        if (!eqInd.isNull()) p.drawPixmap(dx + 96 + 101, dy + 17, eqInd);
        
        // ---- Seek bar (x=6, y=75 within player.main) ----
        QPixmap seekLeft = modernSkin.getBitmap("player.seekbar.left");
        QPixmap seekCenter = modernSkin.getBitmap("player.seekbar.center");
        QPixmap seekRight = modernSkin.getBitmap("player.seekbar.right");
        
        QRect seekRect = modernSeekRect();
        if (!seekLeft.isNull()) p.drawPixmap(seekRect.x(), seekRect.y(), seekLeft);
        if (!seekCenter.isNull()) {
            for (int tx = seekRect.x() + 10; tx < seekRect.right() - 10; tx += seekCenter.width()) {
                int tw = qMin(seekCenter.width(), seekRect.right() - 10 - tx);
                p.drawPixmap(tx, seekRect.y(), seekCenter, 0, 0, tw, seekCenter.height());
            }
        }
        if (!seekRight.isNull()) p.drawPixmap(seekRect.right() - 10, seekRect.y(), seekRight);
        
        // Seek thumb position
        if (trackLengthMs() > 0) {
            double seekFrac = (double)shownPosition() / trackLengthMs();
            QPixmap seekThumb = modernSkin.getBitmap(modernDraggingSeek ? "player.button.seek.pressed" :
                (modernSeekRect().contains(mapFromGlobal(QCursor::pos())) ? "player.button.seek.hover" : "player.button.seek"));
            if (!seekThumb.isNull()) {
                int thumbX = seekRect.x() + (int)((seekRect.width() - seekThumb.width()) * seekFrac);
                p.drawPixmap(thumbX, seekRect.y(), seekThumb);
            }
        }
        
        // ---- Playback buttons ----
        // Button backgrounds
        auto drawBg = [&](const QString &id, int bx, int by) {
            QPixmap px = modernSkin.getBitmap(id);
            if (!px.isNull()) p.drawPixmap(bx, by + py, px);
        };
        drawBg("player.button.previous.bg", 4, 93);
        drawBg("player.button.play.bg", 34, 93);
        drawBg("player.button.pause.bg", 64, 93);
        drawBg("player.button.stop.bg", 94, 93);
        drawBg("player.button.next.bg", 124, 93);
        
        // Playback status overlay on buttons
        QString btnStatusBmp;
        if (player->playbackState() == QMediaPlayer::PlayingState)
            btnStatusBmp = "player.button.status.play";
        else if (player->playbackState() == QMediaPlayer::PausedState)
            btnStatusBmp = "player.button.status.pause";
        else
            btnStatusBmp = "player.button.status.stop";
        QPixmap btnStatusPx = modernSkin.getBitmap(btnStatusBmp);
        if (!btnStatusPx.isNull()) p.drawPixmap(34, py + 93, btnStatusPx);
        
        // Button images with hover/pressed states
        drawModernBtn(MB_PREV, "player.button.previous", "player.button.previous.hover", "player.button.previous.pressed");
        drawModernBtn(MB_PLAY, "player.button.play", "player.button.play.hover", "player.button.play.pressed");
        drawModernBtn(MB_PAUSE, "player.button.pause", "player.button.pause.hover", "player.button.pause.pressed");
        drawModernBtn(MB_STOP, "player.button.stop", "player.button.stop.hover", "player.button.stop.pressed");
        drawModernBtn(MB_NEXT, "player.button.next", "player.button.next.hover", "player.button.next.pressed");
        
        // ---- Volume area ----
        QPixmap volBg = modernSkin.getBitmap("player.volume.bg");
        if (!volBg.isNull()) p.drawPixmap(183, py + 100, volBg);
        
        // Volume bar fill
        QPixmap volBar = modernSkin.getBitmap("player.volumebar");
        if (!volBar.isNull()) {
            int fillW = (int)(10.0 * volume / 255.0);
            if (fillW > 0) p.drawPixmap(185, py + 115, volBar, 0, 0, fillW, volBar.height());
        }
        
        // Volume slider thumb
        QRect volRect = modernVolumeRect();
        double volFrac = volume / 255.0;
        QPixmap volThumb = modernSkin.getBitmap(modernDraggingVolume ? "player.button.volume.pressed" :
            "player.button.volume");
        if (!volThumb.isNull()) {
            int thumbX = volRect.x() + (int)((volRect.width() - volThumb.width()) * volFrac);
            p.drawPixmap(thumbX, volRect.y(), volThumb);
        }
        
        // ---- Mute button ----
        QPixmap muteBg = modernSkin.getBitmap("player.button.mute.bg");
        if (!muteBg.isNull()) p.drawPixmap(160, py + 99, muteBg);
        // (Mute toggle drawn with drawModernBtn)
        bool isMuted = (waOutputVolume(player, audioOutput) < 0.01f && volume > 0);
        QString muteId = isMuted ? "player.button.mute.on" : "player.button.mute.off";
        if (modernPressed == MB_MUTE) muteId = isMuted ? "player.button.mute.on.pressed" : "player.button.mute.off.pressed";
        QPixmap mutePx = modernSkin.getBitmap(muteId);
        if (!mutePx.isNull()) p.drawPixmap(164, py + 104, mutePx);
        
        // ---- MLPL buttons area ----
        QPixmap mlplBg = modernSkin.getBitmap("player.button.mlpl.bg");
        if (!mlplBg.isNull()) p.drawPixmap(W - 94, py + 69, mlplBg);
        
        drawModernBtn(MB_EJECT, "player.button.eject", "player.button.eject.hover", "player.button.eject.pressed");
        
        // PL button (active state when playlist visible)
        {
            QString plId = plBtnOn ? "player.button.pl.active" : "player.button.pl";
            if (modernPressed == MB_PL) plId = "player.button.pl.pressed";
            else if (modernHovered == MB_PL) plId = "player.button.pl.hover";
            QPixmap px = modernSkin.getBitmap(plId);
            QRect r = modernButtonRect(MB_PL);
            if (!px.isNull()) p.drawPixmap(r.x(), r.y(), px);
        }
        // ML button (active state when ML visible)
        {
            QString mlId = (mediaLibraryWindow && mediaLibraryWindow->isVisible()) ? "player.button.ml.active" : "player.button.ml";
            if (modernPressed == MB_ML) mlId = "player.button.ml.pressed";
            else if (modernHovered == MB_ML) mlId = "player.button.ml.hover";
            QPixmap px = modernSkin.getBitmap(mlId);
            QRect r = modernButtonRect(MB_ML);
            if (!px.isNull()) p.drawPixmap(r.x(), r.y(), px);
        }
        
        // ---- Shuffle/Repeat with LED indicators ----
        QPixmap repBg = modernSkin.getBitmap("player.button.repeat.bg");
        QPixmap shufBg = modernSkin.getBitmap("player.button.shuffle.bg");
        if (!repBg.isNull()) p.drawPixmap(W - 44, py + 18, repBg);
        if (!shufBg.isNull()) p.drawPixmap(W - 44, py + 41, shufBg);
        
        drawModernBtn(MB_REPEAT, "player.button.repeat", "player.button.repeat.hover", "player.button.repeat.pressed");
        drawModernBtn(MB_SHUFFLE, "player.button.shuffle", "player.button.shuffle.hover", "player.button.shuffle.pressed");
        
        // LED indicators
        QPixmap ledOn = modernSkin.getBitmap("player.led.on");
        QPixmap ledOff = modernSkin.getBitmap("player.led.off");
        if (!ledOn.isNull() && !ledOff.isNull()) {
            p.drawPixmap(W - 19, py + 22, repeatOn ? ledOn : ledOff);
            p.drawPixmap(W - 19, py + 45, shuffleOn ? ledOn : ledOff);
        }
        
        // ---- Bolt icon (about button) ----
        QPixmap boltBg = modernSkin.getBitmap("player.button.bolt.bg");
        QPixmap bolt = modernSkin.getBitmap("player.button.bolt");
        if (!boltBg.isNull()) p.drawPixmap(W - 31, py + 101, boltBg);
        if (!bolt.isNull()) p.drawPixmap(W - 31, py + 101, bolt);
        
        // ---- Resizer ----
        QPixmap resizer = modernSkin.getBitmap("player.resizer");
        if (!resizer.isNull()) p.drawPixmap(W - 17, py + 108, resizer);
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    void processAudioBuffer(const QAudioBuffer &buffer) {
        const QAudioFormat fmt = buffer.format();
        int channels = fmt.channelCount();
        int sampleCount = buffer.frameCount();
        if (channels > 0)
            sampleCount = qMin(sampleCount, buffer.sampleCount() / channels);
        
        // Update media info from audio format
        mediaChannels = channels;
        int sr = fmt.sampleRate();
        if (sr > 0) mediaSampleRate = sr / 1000; // e.g. 44100 -> 44

        // ---- VISUALIZATION (always runs, regardless of EQ) ----
        auto extractData = [&](auto *data) {
            float scale = 1.0f;
            if constexpr (std::is_same_v<std::remove_const_t<decltype(*data)>, qint16>)
                scale = 1.0f / 32768.0f;

            for (int i = 0; i < 75 && i < sampleCount; i++)
                oscData[i] = data[i * channels] * scale;

            float fftInput[512];
            memset(fftInput, 0, sizeof(fftInput));
            int n = qMin(sampleCount, 512);
            for (int i = 0; i < n; i++)
                fftInput[i] = data[i * channels] * scale;

            float magnitudes[256];
            fft512(fftInput, magnitudes);

            // Logarithmic bin mapping (octave-based, matching Winamp's original sa_tab[])
            // Maps 256 FFT bins into 19 display bars with log-frequency grouping
            static const int sa_bins[20] = {
                1, 2, 3, 4, 6, 8, 11, 15, 21, 29,
                40, 54, 74, 101, 137, 187, 208, 230, 245, 256
            };
            for (int i = 0; i < 19; i++) {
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

        // Extract visualization data + VU meter
        if (fmt.sampleFormat() == QAudioFormat::Int16) {
            extractData(buffer.constData<qint16>());
            const qint16 *data = buffer.constData<qint16>();
            float lSum = 0, rSum = 0;
            int n = qMin(sampleCount, 512);
            for (int i = 0; i < n; i++) {
                float l = data[i * channels] / 32768.0f;
                float r = (channels > 1) ? data[i * channels + 1] / 32768.0f : l;
                lSum += l * l;
                rSum += r * r;
            }
            vuData[0] = sqrtf(lSum / n) * 3.0f;
            vuData[1] = sqrtf(rSum / n) * 3.0f;
            if (milkdropWindow && milkdropWindow->isVisible())
                milkdropWindow->feedPCMInt16(buffer.constData<qint16>(), sampleCount, channels);
        } else if (fmt.sampleFormat() == QAudioFormat::Float) {
            extractData(buffer.constData<float>());
            const float *data = buffer.constData<float>();
            float lSum = 0, rSum = 0;
            int n = qMin(sampleCount, 512);
            for (int i = 0; i < n; i++) {
                float l = data[i * channels];
                float r = (channels > 1) ? data[i * channels + 1] : l;
                lSum += l * l;
                rSum += r * r;
            }
            vuData[0] = sqrtf(lSum / n) * 3.0f;
            vuData[1] = sqrtf(rSum / n) * 3.0f;
            if (milkdropWindow && milkdropWindow->isVisible())
                milkdropWindow->feedPCMFloat(buffer.constData<float>(), sampleCount, channels);
        }

        // ---- Output processing (EQ and/or balance) ----
        // QAudioOutput has no pan control. Whenever the equalizer is on, or
        // balance is off-center, mute the direct device and write the shaped
        // samples through QAudioSink. Centered balance with EQ off stays on
        // the direct device.
        const bool eqOn = eqWindow && eqWindow->isEnabled();
        if (playbackDspNeeded(eqOn, balance)) {
            const int sampleRate = fmt.sampleRate();

            // Network streams can deliver buffers before the container format is
            // resolved (sampleRate/channels == 0). Skip those without muting the
            // direct output or touching the sink state, otherwise the direct path
            // gets muted here while the QAudioSink below never gets created.
            if (sampleRate <= 0 || channels <= 0)
                return;

            if (sampleRate != eqSampleRate || channels != eqChannels) {
                eqSampleRate = sampleRate;
                eqChannels = qMin(channels, 2);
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

            if (!audioSinkDevice)
                return;

            if (!eqDspActive) {
                waSetOutputVolume(player, audioOutput, 0.0f);
                eqDspActive = true;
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

            if (fmt.sampleFormat() == QAudioFormat::Int16) {
                const qint16 *src = buffer.constData<qint16>();
                for (int i = 0; i < sampleCount; i++) {
                    for (int ch = 0; ch < eqChannels; ch++)
                        eqDspFloatBuf[i * eqChannels + ch] = (src[i * channels + ch] / 32768.0f) * preampGain;
                }
            } else if (fmt.sampleFormat() == QAudioFormat::Float) {
                const float *src = buffer.constData<float>();
                for (int i = 0; i < sampleCount; i++) {
                    for (int ch = 0; ch < eqChannels; ch++)
                        eqDspFloatBuf[i * eqChannels + ch] = src[i * channels + ch] * preampGain;
                }
            } else {
                return;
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

            if (audioSinkDevice) {
                const char *out = reinterpret_cast<const char *>(eqDspOutBuf.constData());
                const qint64 bytes = static_cast<qint64>(totalSamples) * static_cast<qint64>(sizeof(float));
                auto sinkWrite = [&](const char *data, qint64 count) {
                    return writeAcceptedBytes(data, count, [&](const char *ptr, qint64 len) {
                        return audioSinkDevice->write(ptr, len);
                    });
                };
                // QAudioSink::write can accept only part of the buffer. Keep
                // calling until it accepts nothing, and hold the tail for the
                // next callback. Cap the hold so a stalled device cannot grow
                // latency without bound; the oldest samples are dropped.
                if (!eqSinkPending.isEmpty()) {
                    const qint64 flushed = sinkWrite(eqSinkPending.constData(), eqSinkPending.size());
                    if (flushed > 0)
                        eqSinkPending.remove(0, static_cast<int>(flushed));
                }
                const qint64 accepted = sinkWrite(out, bytes);
                if (accepted < bytes)
                    eqSinkPending.append(out + accepted, static_cast<int>(bytes - accepted));
                constexpr int kMaxPending = 256 * 1024;
                if (eqSinkPending.size() > kMaxPending)
                    eqSinkPending.remove(0, eqSinkPending.size() - kMaxPending);
            }
        } else if (eqDspActive) {
            waSetOutputVolume(player, audioOutput, volume / 255.0f);
            eqDspActive = false;
            eqFiltersReady = false;
            if (audioSink) {
                audioSink->stop();
                delete audioSink;
                audioSink = nullptr;
                audioSinkDevice = nullptr;
            }
            eqSinkPending.clear();
            eqSampleRate = 0;
            eqChannels = 0;
        }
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
                                const std::shared_ptr<bool> &started) {
        if (!playlistWindow || !started || !playbackCallbackCurrent(generation))
            return;
        QStringList nested;
        int firstAdded = -1;
        for (const QString &entry : entries) {
            if (!playbackCallbackCurrent(generation))
                return;
            if (isPlaylistPath(entry)) {
                nested.append(entry);
                continue;
            }
            const int before = playlistWindow->trackCount();
            playlistWindow->addTrack(entry);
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
        const QStringList entries = playlistEntries(data, base);
        if (entries.isEmpty()) {
            qWarning() << "No playable entries found in playlist" << path;
            return;
        }
        enqueuePlaylistEntries(entries, depth, generation, started);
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
                if (wasPlaylistVisible && playlistWindow) playlistWindow->show();
                if (wasEqVisible && eqWindow) eqWindow->show();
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
            auto state = player->playbackState();
            if (state == QMediaPlayer::PlayingState) {
                auto ms = player->mediaStatus();
                bool buffering = ms == QMediaPlayer::LoadingMedia || ms == QMediaPlayer::BufferingMedia
                              || ms == QMediaPlayer::StalledMedia;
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
        if (!bmp.text.isNull() && player->playbackState() != QMediaPlayer::StoppedState) {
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
            bool playing = (player->playbackState() != QMediaPlayer::StoppedState);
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
        if (visMode == 1) drawSpectrumAnalyzer(p);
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
        if (player->playbackState() == QMediaPlayer::StoppedState) return;

        if (visMode != 0) {
            for (int i = 0; i < 19; i++) {                   // 19 bars, 1px wide + 1px gap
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
        for (int i = 0; i < 19; i++) {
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
                if (player->playbackState() == QMediaPlayer::PlayingState)
                    player->pause();
                else if (!currentFile.isEmpty())
                    player->play();
                else
                    openFile();
                break;
            case Qt::Key_V:
                if (event->modifiers() == Qt::NoModifier) {
                    player->stop();
                }
                break;
            case Qt::Key_C:
                player->pause();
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
                        const qint64 len = trackLengthMs();
                        player->setPosition(activeCueStartMs + qBound(qint64(0), jumpMs, len > 0 ? len : jumpMs));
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
                player->setPosition(qMax(activeCueStartMs, player->position() - 5000));
                break;
            case Qt::Key_Right:
                player->setPosition(qMin(activeCueEndMs >= 0 ? activeCueEndMs : player->duration(),
                                         player->position() + 5000));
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
        eqTogAct->setChecked(eqBtnOn);
        QAction *plTogAct = winMenu->addAction("Playlist editor\tAlt+E");
        plTogAct->setCheckable(true);
        plTogAct->setChecked(plBtnOn);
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
                const qint64 len = trackLengthMs();
                player->setPosition(activeCueStartMs + qBound(qint64(0), jumpMs, len > 0 ? len : jumpMs));
            }
        }
        else if (sel == jumpFileAct) onJumpToFile();
        else if (sel == shuffAct) { shuffleOn = sel->isChecked(); update(); }
        else if (sel == repOffAct) { repeatOn = false; repeatTrack = false; update(); }
        else if (sel == repAllAct) { repeatOn = true; repeatTrack = false; update(); }
        else if (sel == repOneAct) { repeatOn = true; repeatTrack = true; update(); }
        else if (sel == eqTogAct) {
            eqBtnOn = sel->isChecked();
            if (eqBtnOn) {
                eqWindow->show();
                if (eqWindow->isSnapped()) eqWindow->followMain();
                else eqWindow->dockBelowMain();
            } else {
                eqWindow->hide();
            }
            update();
        }
        else if (sel == plTogAct) {
            plBtnOn = sel->isChecked();
            if (plBtnOn) {
                playlistWindow->show();
                if (playlistWindow->isSnapped()) playlistWindow->followMain();
                else playlistWindow->dockRightOfMain();
            } else {
                playlistWindow->hide();
            }
            update();
        }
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
            
            // Check seek bar
            QRect seekR = modernSeekRect();
            if (seekR.contains(x, y) && trackLengthMs() > 0) {
                modernDraggingSeek = true;
                double frac = qBound(0.0, (double)(x - seekR.x()) / seekR.width(), 1.0);
                seekDragPos = (qint64)(frac * trackLengthMs());
                update();
                return;
            }
            
            // Check volume slider
            QRect volR = modernVolumeRect();
            if (volR.contains(x, y)) {
                modernDraggingVolume = true;
                double frac = qBound(0.0, (double)(x - volR.x()) / volR.width(), 1.0);
                volume = (int)(frac * 255);
                applyVolume();
                update();
                return;
            }
            
            // Check buttons
            int btn = modernGetButtonAt(x, y);
            if (btn >= 0) {
                modernPressed = btn;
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
            // Seek drag
            if (modernDraggingSeek && trackLengthMs() > 0) {
                QRect seekR = modernSeekRect();
                double frac = qBound(0.0, (double)(x - seekR.x()) / seekR.width(), 1.0);
                seekDragPos = (qint64)(frac * trackLengthMs());
                update();
                return;
            }
            // Volume drag
            if (modernDraggingVolume) {
                QRect volR = modernVolumeRect();
                double frac = qBound(0.0, (double)(x - volR.x()) / volR.width(), 1.0);
                volume = (int)(frac * 255);
                applyVolume();
                update();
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
            modernHovered = modernGetButtonAt(x, y);
            if (oldHover != modernHovered) update();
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
            if (modernDraggingSeek || modernDraggingVolume) {
                commitSeekDrag();
                modernDraggingSeek = false;
                modernDraggingVolume = false;
                update();
                return;
            }
            if (modernPressed >= 0) {
                int x = skinPos(event).x();
                int y = skinPos(event).y();
                int btn = modernGetButtonAt(x, y);
                if (btn == modernPressed) {
                    // Execute action based on button index
                    switch (btn) {
                        case MB_PREV:
                            playPrevious();
                            break;
                        case MB_PLAY:
                            playOrResume();
                            break;
                        case MB_PAUSE: player->pause(); break;
                        case MB_STOP: player->stop(); break;
                        case MB_NEXT: {
                            playNext();
                            break;
                        }
                        case MB_EJECT: openFile(); break;
                        case MB_PL:
                            plBtnOn = !plBtnOn;
                            if (plBtnOn) playlistWindow->show();
                            else playlistWindow->hide();
                            break;
                        case MB_ML:
                            if (mediaLibraryWindow) {
                                if (mediaLibraryWindow->isVisible()) mediaLibraryWindow->hide();
                                else mediaLibraryWindow->show();
                            }
                            break;
                        case MB_MUTE: {
                            // Toggle mute
                            if (waOutputVolume(player, audioOutput) > 0.01f) {
                                savedMuteVolume = volume;
                                waSetOutputVolume(player, audioOutput, 0.0f);
                            } else {
                                volume = savedMuteVolume;
                                applyVolume();
                            }
                            break;
                        }
                        case MB_REPEAT:
                            cycleRepeat();
                            break;
                        case MB_SHUFFLE:
                            shuffleOn = !shuffleOn;
                            break;
                        case MB_MINIMIZE: showMinimized(); break;
                        case MB_CLOSE: close(); break;
                    }
                }
                modernPressed = -1;
                update();
                return;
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
                    case 2: fadeThenExecute([this]() { player->pause(); }); break;  // Pause
                    case 3: fadeThenExecute([this]() { player->stop(); }); break;   // Stop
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
            kAudioFileFilter);
        if (!fileName.isEmpty()) {
            if (isCuePath(fileName) || !matchingCueForAudio(fileName).isEmpty()) {
                openCueSheet(isCuePath(fileName) ? fileName : matchingCueForAudio(fileName));
                return;
            }
            currentFile = fileName;
            routeVideoWindow(fileName);
            waSetSource(player, QUrl::fromLocalFile(fileName));
            player->play();
            playlistWindow->addTrack(fileName);
            RecentFilesManager::instance().addFile(fileName);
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
                        QStringList filters = {"*.mp3", "*.wav", "*.flac", "*.ogg", "*.m4a", "*.aac",
                                               "*.avi", "*.mkv", "*.mp4", "*.m4v", "*.webm", "*.mov",
                                               "*.mpg", "*.mpeg", "*.wmv", "*.ogv"};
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
    
    // Local path for file URLs, full URL for streams. toLocalFile() is empty
    // for http(s), which used to blank currentFile after a gapless swap.
    static QString locationFromMediaUrl(const QUrl &url) {
        if (url.isLocalFile())
            return url.toLocalFile();
        if (url.isValid() && !url.scheme().isEmpty())
            return url.toString();
        return QString();
    }

    void watchPlayer(QMediaPlayer *p) {
        if (!p)
            return;
        connect(p, &QMediaPlayer::positionChanged, this, [this, p](qint64) {
            if (p == player)
                update();
        });
        connect(p, &QMediaPlayer::hasVideoChanged, this, [this, p](bool hasVideo) {
            if (p == player)
                applyVideoAvailability(hasVideo);
        });
        connect(p, &QMediaPlayer::mediaStatusChanged, this, [this, p](QMediaPlayer::MediaStatus status) {
            if (cueSeekPending && p == player && activeCueStartMs > 0 &&
                (status == QMediaPlayer::LoadedMedia || status == QMediaPlayer::BufferedMedia ||
                 status == QMediaPlayer::BufferingMedia)) {
                player->setPosition(activeCueStartMs);
                cueSeekPending = false;
            }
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
            player->stop();
            update();
            return;
        }

        if (repeatOn && repeatTrack) {
            cueAtEnd = false;
            player->setPosition(activeCueStartMs);
            player->play();
            return;
        }

        if (nextPlayer && waSource(nextPlayer).isValid() && !shuffleOn) {
            // The next player may already be running for a crossfade. Drop the
            // fade flag without pausing it, then let the normal gapless swap
            // take the PCM tap. The buffer output itself is not destroyed.
            crossfadeActive = false;
            crossfadeOutGain = 1.f;
            std::swap(player, nextPlayer);
            std::swap(audioOutput, nextAudioOutput);
            attachActivePlayerOutputs();
            player->play();

            const QString loc = locationFromMediaUrl(waSource(player));
            int nextIdx = -1;
            if (playlistWindow) {
                int curIdx = playlistWindow->playingTrackIndex();
                if (curIdx < 0)
                    curIdx = playlistWindow->currentTrackIndex();
                const int count = playlistWindow->trackCount();
                if (curIdx + 1 < count)
                    nextIdx = curIdx + 1;
                else if (repeatOn && count > 0)
                    nextIdx = 0;
                if (nextIdx >= 0)
                    playlistWindow->setCurrentTrackIndex(nextIdx);
            }
            if (nextIdx >= 0 && playlistWindow) {
                const QString fromList = playlistWindow->trackAt(nextIdx);
                currentFile = !fromList.isEmpty() ? fromList : loc;
                playlistWindow->notePlayingTrack(currentFile);
                const CueSpan span = playlistWindow->spanAt(nextIdx);
                activeCueStartMs = span.startMs;
                activeCueEndMs = span.endMs;
                cueAtEnd = false;
                cueSeekPending = span.startMs > 0;
                if (cueSeekPending && player->mediaStatus() != QMediaPlayer::LoadingMedia)
                    player->setPosition(span.startMs);
                if (!span.title.isEmpty())
                    metaTitle = span.title;
            } else if (!loc.isEmpty()) {
                currentFile = loc;
            }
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

        playNext();
    }

    // Preload the next track for smoother transitions (gapless playback).
    // Always clears nextPlayer when there is nothing to preload. After a swap
    // the idle player still holds the track that just finished; leaving that
    // source in place makes the following end-of-track replay it.
    void preloadNextTrack() {
        if (retiring)
            return;
        auto clearNext = [this]() {
            if (nextPlayer)
                waSetSource(nextPlayer, QUrl());
        };
        if (!playlistWindow || !nextPlayer) {
            clearNext();
            return;
        }
        const int count = playlistWindow->trackCount();
        if (count == 0 || shuffleOn || (repeatOn && repeatTrack)) {
            clearNext();
            return;
        }
        int nextIdx = playlistWindow->playingTrackIndex();
        if (nextIdx < 0)
            nextIdx = playlistWindow->currentTrackIndex();
        nextIdx += 1;
        if (nextIdx >= count) {
            if (repeatOn)
                nextIdx = 0;
            else {
                clearNext();
                return;
            }
        }
        const QString nextFile = playlistWindow->trackAt(nextIdx);
        const int playingIdx = playlistWindow->playingTrackIndex();
        if (isDiscLocation(nextFile) || (playingIdx >= 0 && isDiscLocation(playlistWindow->trackAt(playingIdx)))) {
            clearNext();
            return;
        }
        if (QFile::exists(nextFile))
            waSetSource(nextPlayer, QUrl::fromLocalFile(nextFile));
        else if (isRemoteMediaLocation(nextFile))
            waSetSource(nextPlayer, QUrl::fromUserInput(nextFile));
        else
            clearNext();
    }
    
public:
    void playAudioCd() { startDisc(DiscKind::AudioCd); }
    void playDvd() { startDisc(DiscKind::Dvd); }
    void playBluRay() { startDisc(DiscKind::BluRay); }

    void playTrack(const QString &fileName) {
        cancelCrossfade();
        if (retiring || fileName.isEmpty()) return;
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
            if (playlistWindow)
                playlistWindow->notePlayingTrack(fileName);
            currentFile = fileName;
            // Reset media info — will be refreshed by metaDataChanged and processAudioBuffer
            mediaBitrate = 0;
            mediaSampleRate = 0;
            mediaChannels = 0;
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
            activeCueStartMs = cueStart;
            activeCueEndMs = cueEnd;
            cueSeekPending = cueStart > 0;
            cueAtEnd = false;
            waSetSource(player, QUrl::fromLocalFile(fileName));
            player->play();
            if (cueSeekPending && player->mediaStatus() != QMediaPlayer::LoadingMedia)
                player->setPosition(cueStart);
            RecentFilesManager::instance().addFile(fileName);
            updateTrayTooltip();
            update();
            
            // Show song change notification (matches Windows balloon tooltips)
            if (showSongNotifications && trayIcon) {
                QString title = metaTitle.isEmpty() ? QFileInfo(fileName).completeBaseName() : metaTitle;
                trayIcon->showMessage("Winamp", title, QSystemTrayIcon::Information, 3000);
            }
            
            // Preload next track for gapless playback
            preloadNextTrack();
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
        if (nextPlayer && nextPlayer->playbackState() == QMediaPlayer::PlayingState)
            nextPlayer->pause();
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
        if (!crossfadeOn || crossfadeSeconds <= 0 || dur <= 0 ||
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
        if (playlistWindow) {
            const int cur = playlistWindow->playingTrackIndex();
            const int upcoming = cur + 1;
            if (upcoming >= 0 && upcoming < playlistWindow->trackCount() &&
                playlistWindow->spanAt(upcoming).startMs > 0) {
                if (crossfadeActive)
                    cancelCrossfade();
                return;
            }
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
            nextPlayer->play();
        }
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
    void fadeThenExecute(std::function<void()> action) {
        if (!fadeOnStopPause || !audioOutput || waOutputVolume(player, audioOutput) <= 0.001f) {
            action();
            return;
        }
        const int steps = 8;
        const float startVol = waOutputVolume(player, audioOutput);
        auto step = std::make_shared<int>(0);
        QTimer *fadeTimer = new QTimer(this);
        connect(fadeTimer, &QTimer::timeout, this, [this, fadeTimer, action, startVol, steps, step]() {
            (*step)++;
            float v = startVol * (1.0f - float(*step) / steps);
            waSetOutputVolume(player, audioOutput, qMax(0.0f, v));
            if (*step >= steps) {
                fadeTimer->stop();
                fadeTimer->deleteLater();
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
            if (repeatOn && repeatTrack) {
                cueAtEnd = false;
                player->setPosition(activeCueStartMs);
                player->play();
            } else if (count > 0 && idx >= 0 && (idx + 1 < count || repeatOn))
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
        if (alwaysOnTop) {
            waSetStayOnTop(this, true);
            show();
        }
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
        playlistWindow->setCurrentTrackIndex(playlistWindow->allTracks().indexOf(currentFile));

        if (continuePlaybackOnStartup && !currentFile.isEmpty() && QFile::exists(currentFile)) {
            playFile(currentFile);
        }
        
        // Classic layout: force-dock EQ under main, playlist to the right, and
        // mark them snapped so followMain works when the main window is dragged.
        eqWindow->dockBelowMain();
        playlistWindow->dockRightOfMain();
        
        // Show/hide child windows based on saved state
        if (eqBtnOn) eqWindow->show();
        if (plBtnOn) playlistWindow->show();
        
        update();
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
            if (player && player->playbackState() == QMediaPlayer::PlayingState)
                player->pause();
            else if (player)
                player->play();
            break;
        case GlobalHotkeys::Stop:
            if (player)
                player->stop();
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
    int saBarHeight[19];       // Current bar heights (0-15) for smooth fall-off
    float saBarFalloffAccum[19]; // Fractional carry for saFalloffSpeed-scaled bar decay
    int saPeakHeight[19];      // Peak dot positions
    float saPeakVel[19];       // Peak dot fall velocity
    float spectrumData[75];    // FFT spectrum bands (0.0-1.0)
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
    bool isModernSkin = false;
    int modernHovered = -1;  // hovered button index for modern skin
    int modernPressed = -1;  // pressed button index
    bool modernDraggingSeek = false;
    qint64 seekDragPos = -1;   // target while dragging a seek bar; seek happens on release
    bool modernDraggingVolume = false;
    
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
                    if (eqWasVisible && eqWindow) eqWindow->show();
                    if (plWasVisible && playlistWindow) playlistWindow->show();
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
            if (player->playbackState() == QMediaPlayer::PlayingState) {
                player->pause();
            } else if (player->playbackState() == QMediaPlayer::PausedState) {
                player->play();
            } else if (playlistWindow && playlistWindow->trackCount() > 0) {
                playlistWindow->playCurrentTrack();
            }
        });
        Q_UNUSED(playPauseAction);
        trayMenu->addAction("Stop", this, [this]() { player->stop(); update(); });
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
                    if (eqBtnOn && eqWindow) eqWindow->show();
                    if (plBtnOn && playlistWindow) playlistWindow->show();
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
