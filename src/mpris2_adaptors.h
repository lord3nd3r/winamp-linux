// mpris2_adaptors.h — DBus MPRIS2 Integration
#pragma once

#include <functional>
#include <QObject>
#include <QStringList>
#include <QMap>
#include <QVariant>
#if defined(QT_DBUS_LIB)
#include <QDBusAbstractAdaptor>
#include <QDBusObjectPath>
#include <QDBusMessage>
#include <QDBusConnection>
#endif
#include <QApplication>
#include <QMediaPlayer>
#include <QMediaMetaData>
#include "chiptune_player.h" 

#if defined(QT_DBUS_LIB) && QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
class Mpris2RootAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ canQuit)
    Q_PROPERTY(bool CanRaise READ canRaise)
    Q_PROPERTY(bool HasTrackList READ hasTrackList)
    Q_PROPERTY(QString Identity READ identity)
    Q_PROPERTY(QStringList SupportedUriSchemes READ supportedUriSchemes)
    Q_PROPERTY(QStringList SupportedMimeTypes READ supportedMimeTypes)

public:
    explicit Mpris2RootAdaptor(QObject *parent) : QDBusAbstractAdaptor(parent) {}

    bool canQuit() const { return true; }
    bool canRaise() const { return true; }
    bool hasTrackList() const { return false; }
    QString identity() const { return "Winamp"; }
    QStringList supportedUriSchemes() const { return {"file", "http", "https"}; }
    QStringList supportedMimeTypes() const {
        QStringList mimes = {"audio/mpeg", "audio/x-wav", "audio/ogg", "audio/flac", "audio/x-m4a",
                             "audio/aac", "audio/opus", "audio/x-ms-wma"};
        mimes.append(Chiptune::supportedMimeTypes());
        return mimes;
    }

public slots:
    void Raise() {
        QWidget *w = qobject_cast<QWidget*>(parent());
        if (w) { w->show(); w->raise(); w->activateWindow(); }
    }
    void Quit() { QApplication::quit(); }
};

class Mpris2PlayerAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ playbackStatus)
    Q_PROPERTY(double Rate READ rate WRITE setRate)
    Q_PROPERTY(QVariantMap Metadata READ metadata)
    Q_PROPERTY(double Volume READ volume WRITE setVolume)
    Q_PROPERTY(qlonglong Position READ position)
    Q_PROPERTY(double MinimumRate READ minimumRate)
    Q_PROPERTY(double MaximumRate READ maximumRate)
    Q_PROPERTY(bool CanGoNext READ canGoNext)
    Q_PROPERTY(bool CanGoPrevious READ canGoPrevious)
    Q_PROPERTY(bool CanPlay READ canPlay)
    Q_PROPERTY(bool CanPause READ canPause)
    Q_PROPERTY(bool CanSeek READ canSeek)
    Q_PROPERTY(bool CanControl READ canControl)

public:
    Mpris2PlayerAdaptor(QMediaPlayer *player, QAudioOutput *audioOut, QObject *parent)
        : QDBusAbstractAdaptor(parent), m_player(nullptr), m_audioOutput(nullptr) {
        setActivePlayer(player, audioOut);
    }

    std::function<qint64()> trackLength, trackPosition;
    std::function<void(qint64)> seekTrack;
    std::function<void()> playTrack, pauseTrack, stopTrack;
    std::function<QString()> playbackStatusOverride;
    std::function<QVariantMap()> metadataOverride;

    void notifyStateChanged() {
        emitPropertyChanged("PlaybackStatus", playbackStatus());
        emitPropertyChanged("Metadata", metadata());
    }

    // Gapless playback swaps the QMediaPlayer that is actually playing.
    // Follow that object so status, metadata, and volume stay on the live one.
    void setActivePlayer(QMediaPlayer *player, QAudioOutput *audioOut) {
        if (m_player == player && m_audioOutput == audioOut)
            return;
        if (m_player)
            QObject::disconnect(m_player, nullptr, this, nullptr);
        m_player = player;
        m_audioOutput = audioOut;
        if (!m_player || !m_audioOutput)
            return;
        connect(m_player, &QMediaPlayer::playbackStateChanged, this, [this]() {
            emitPropertyChanged("PlaybackStatus", playbackStatus());
        });
        connect(m_player, &QMediaPlayer::metaDataChanged, this, [this]() {
            emitPropertyChanged("Metadata", metadata());
        });
        emitPropertyChanged("PlaybackStatus", playbackStatus());
        emitPropertyChanged("Metadata", metadata());
        emitPropertyChanged("Volume", volume());
    }

    QMediaPlayer *activePlayer() const { return m_player; }
    QAudioOutput *activeAudioOutput() const { return m_audioOutput; }

    QString playbackStatus() const {
        if (playbackStatusOverride) {
            const QString s = playbackStatusOverride();
            if (!s.isEmpty())
                return s;
        }
        switch (m_player->playbackState()) {
            case QMediaPlayer::PlayingState: return "Playing";
            case QMediaPlayer::PausedState: return "Paused";
            default: return "Stopped";
        }
    }
    
    double rate() const { return 1.0; }
    void setRate(double) {} // Not supported
    double minimumRate() const { return 1.0; }
    double maximumRate() const { return 1.0; }

    QVariantMap metadata() const {
        if (metadataOverride) {
            const QVariantMap custom = metadataOverride();
            if (!custom.isEmpty())
                return custom;
        }
        QVariantMap map;
        QUrl source = waSource(m_player);
        const QString trackToken = source.isValid()
            ? QString::fromLatin1(source.toString().toUtf8().toHex())
            : QStringLiteral("none");
        map["mpris:trackid"] = QVariant::fromValue(
            QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/Track/") + trackToken));
        if (durationMs() > 0)
            map["mpris:length"] = durationMs() * 1000; // microseconds
        
        QMediaMetaData meta = m_player->metaData();
        QString title = meta.stringValue(QMediaMetaData::Title);
        if (!title.isEmpty()) map["xesam:title"] = title;
        
        QString artist = meta.stringValue(QMediaMetaData::AlbumArtist);
        if (artist.isEmpty()) artist = meta.stringValue(QMediaMetaData::ContributingArtist);
        if (!artist.isEmpty()) map["xesam:artist"] = QStringList{artist};
        
        QString album = meta.stringValue(QMediaMetaData::AlbumTitle);
        if (!album.isEmpty()) map["xesam:album"] = album;

        if (source.isValid()) map["xesam:url"] = source.toString();
        
        return map;
    }

    double volume() const;
    void setVolume(double v);

    qint64 durationMs() const { return trackLength ? trackLength() : m_player->duration(); }
    qlonglong position() const { return (trackPosition ? trackPosition() : m_player->position()) * 1000; } // microseconds

    bool canGoNext() const { return true; }
    bool canGoPrevious() const { return true; }
    bool canPlay() const { return true; }
    bool canPause() const { return true; }
    bool canSeek() const { return durationMs() > 0; }
    bool canControl() const { return true; }

public slots:
    void Next();
    void Previous();
    void Pause() { if (pauseTrack) pauseTrack(); else m_player->pause(); }
    void PlayPause() {
        if (playbackStatus() == "Playing")
            Pause();
        else
            Play();
    }
    void Stop() { if (stopTrack) stopTrack(); else m_player->stop(); }
    void Play() { if (playTrack) playTrack(); else m_player->play(); }
    void Seek(qlonglong offset) {
        seekMs(position() / 1000 + offset / 1000);
    }
    void SetPosition(const QDBusObjectPath &, qlonglong pos) {
        seekMs(pos / 1000);
    }
    void OpenUri(const QString &uri);

private:
    void seekMs(qint64 value) {
        if (seekTrack) seekTrack(value);
        else m_player->setPosition(qBound(qint64(0), value, durationMs()));
    }

    void emitPropertyChanged(const QString &property, const QVariant &value) {
        QDBusMessage msg = QDBusMessage::createSignal(
            "/org/mpris/MediaPlayer2",
            "org.freedesktop.DBus.Properties",
            "PropertiesChanged");
        msg << "org.mpris.MediaPlayer2.Player";
        QVariantMap changedProps;
        changedProps[property] = value;
        msg << changedProps;
        msg << QStringList();
        QDBusConnection::sessionBus().send(msg);
    }

    QMediaPlayer *m_player;
    QAudioOutput *m_audioOutput;
};
#endif

