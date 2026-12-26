// chiptune_player.h — Native chiptune and tracker playback (libopenmpt, libgme, libsidplayfp)
#pragma once

#include <cstdint>
#include <functional>
#include <memory>

#include <QObject>
#include <QMediaPlayer>
#include <QString>
#include <QStringList>
#include <QVector>
#include <QtGlobal>

class QTimer;
class QIODevice;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
class QAudioSink;
#else
class QAudioOutput;
#endif

// Qt 5 calls the playback state enum QMediaPlayer::State; Qt 6 renamed it.
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
using PlaybackState = QMediaPlayer::PlaybackState;
#else
using PlaybackState = QMediaPlayer::State;
#endif

namespace Chiptune {

inline constexpr int kSampleRate = 44100;
inline constexpr int kChannels = 2;
inline constexpr qint64 kDefaultDurationMs = 180000; // 3:00 for looping tunes without embedded length
inline constexpr qint64 kDefaultFadeMs = 5000;       // 5s smooth fade-out at end of looping tunes

enum class Backend {
    None,
    OpenMpt,
    Gme,
    Sid
};

struct Metadata {
    bool valid = false;
    Backend backend = Backend::None;
    QString title;
    QString artist;
    QString album;
    QString format;
    qint64 durationMs = 0;
    int sampleRate = kSampleRate;
    int channels = kChannels;
    int subsongCount = 1;
    bool hasExactLength = false;
};

bool hasOpenMptSupport();
bool hasGmeSupport();
bool hasSidSupport();
bool hasAnySupport();

// Lowercase extensions without leading dots for all enabled backends.
QStringList supportedExtensions();
// "*.ext" patterns for QDir / QDirIterator directory scans.
QStringList supportedGlobFilters();
// Space-separated "*.ext" list suitable for QFileDialog filters (empty if none enabled).
QString fileDialogFilterPatterns();
// MIME types for enabled backends (used by MPRIS2).
QStringList supportedMimeTypes();

Backend backendForPath(const QString &path);
bool isChiptuneFile(const QString &path);

// Fast header/metadata probe without initializing an audio sink.
Metadata probeMetadata(const QString &path);

// Headless PCM decoder rendering interleaved stereo float frames at 44100 Hz.
class Decoder {
public:
    Decoder();
    ~Decoder();

    Decoder(const Decoder &) = delete;
    Decoder &operator=(const Decoder &) = delete;

    bool open(const QString &path, QString *errorOut = nullptr);
    void close();
    bool isOpen() const;

    const Metadata &metadata() const { return m_meta; }
    qint64 durationMs() const { return m_durationMs; }
    qint64 positionMs() const;
    int sampleRate() const { return kSampleRate; }
    int channels() const { return kChannels; }

    // Override default duration/fade for looping tunes (primarily for testing).
    void setLoopDurationMs(qint64 durationMs, qint64 fadeMs = kDefaultFadeMs);

    // Renders up to maxFrames stereo float frames into interleavedOut (size >= maxFrames * 2).
    // Returns frames rendered; 0 indicates end of track.
    int readFrames(float *interleavedOut, int maxFrames);
    bool seekMs(qint64 targetMs);

private:
    struct Impl;
#if defined(WINAMP_HAVE_SIDPLAYFP)
    friend uint_least32_t renderSidSamples(Decoder::Impl *impl, short *out, uint_least32_t sampleCount);
#endif
    std::unique_ptr<Impl> m_impl;
    Metadata m_meta;
    qint64 m_durationMs = 0;
    qint64 m_loopDurationOverrideMs = 0;
    qint64 m_fadeMs = kDefaultFadeMs;
    bool m_applyLoopFade = false;
    qint64 m_renderedFrames = 0;
    bool m_eof = false;
};

// Qt audio player driving Decoder -> optional PCM DSP/meter hook -> QAudioSink (Qt6) / QAudioOutput (Qt5).
class Player : public QObject {
    Q_OBJECT

public:
    explicit Player(QObject *parent = nullptr);
    ~Player() override;

    bool load(const QString &path, QString *errorOut = nullptr);
    void play();
    void pause();
    void stop();
    void unload();
    bool seek(qint64 positionMs);

    bool isLoaded() const { return m_decoder.isOpen(); }
    PlaybackState playState() const { return m_state; }
    qint64 duration() const { return m_decoder.durationMs(); }
    qint64 position() const { return m_decoder.positionMs(); }
    const Metadata &metadata() const { return m_decoder.metadata(); }
    QString currentPath() const { return m_path; }

    // Optional hook invoked on each decoded stereo float chunk before output.
    // May inspect samples (meters/visualizers) and modify them in place (EQ, balance, volume, mute).
    std::function<void(float *interleavedStereo, int frames, int sampleRate)> pcmProcessor;

signals:
    void playStateChanged(PlaybackState state);
    void positionChanged(qint64 positionMs);
    void durationChanged(qint64 durationMs);
    void trackFinished();
    void errorOccurred(const QString &message);

private:
    void setState(PlaybackState state);
    bool ensureAudioOutput(QString *errorOut = nullptr);
    void destroyAudioOutput();
    void pumpAudio();

    Decoder m_decoder;
    QString m_path;
    PlaybackState m_state = QMediaPlayer::StoppedState;
    QTimer *m_pumpTimer = nullptr;
    QIODevice *m_audioDevice = nullptr;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QAudioSink *m_audioSink = nullptr;
#else
    QAudioOutput *m_audioSink = nullptr;
#endif
    QVector<float> m_floatBuf;
    QByteArray m_pendingBytes;
    bool m_drainingEof = false;
    qint64 m_lastReportedPosMs = -1;
};

} // namespace Chiptune

