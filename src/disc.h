// disc.h — Optional CD, DVD, and Blu-ray support.
// The libraries are detected at build time. This header stays free of them
// so the TOC mapping can be tested without a drive or those packages.
#pragma once

#include <QList>
#include <QString>
#include <QUrl>
#include <QVector>

class QAction;
class QIODevice;

enum class DiscKind { AudioCd, Dvd, BluRay };

struct DiscSupport {
    bool audioCd = false;
    bool dvd = false;
    bool bluray = false;
    QString audioCdReason;
    QString dvdReason;
    QString blurayReason;
};

// One audio track from a disc table of contents. Sectors are CD frames
// (1/75 second). `number` is the CD track number, starting at 1.
struct DiscTocTrack {
    int number = 0;
    int startLsn = 0;
    int lengthLsn = 0;
    QString title;
    QString performer;
};

struct DiscPlaylistRow {
    QString location;
    QString label;
    qint64 durationMs = 0;
};

struct OpticalDrive {
    QString device;
    QString label;
};

struct VideoDisc {
    bool ok = false;
    bool encrypted = false;
    QString message;
    QString backendUrl;
    QString label;
    QVector<qint64> chaptersMs;
};

struct CdTrackRef {
    bool ok = false;
    QString device;
    int track = 0;
    int startLsn = 0;
    int lengthLsn = 0;
    QString label;
};

DiscSupport discSupport();
void configureDiscMenuAction(QAction *action, DiscKind kind);

QList<OpticalDrive> opticalDrives();

// Pure mapping used by playback and by the tests. A track with no sectors
// is dropped. Titles come from the TOC (CD-Text when the reader filled them).
QList<DiscPlaylistRow> playlistFromAudioCd(const QString &device, const QList<DiscTocTrack> &tracks);
QString discTrackLabel(const DiscTocTrack &track);
qint64 discSectorsToMs(int sectors);

bool isDiscLocation(const QString &location);
bool isCdTrackLocation(const QString &location);
bool isVideoDiscLocation(const QString &location);
QString discLocationLabel(const QString &location);
qint64 discLocationDurationMs(const QString &location);
CdTrackRef parseCdTrackUrl(const QString &location);
DiscKind videoDiscKind(const QString &location);

// Reads the TOC with libcdio when this build has it. CD-Text is copied
// when the disc carries it. No MusicBrainz or CDDB lookup.
struct AudioCdDisc {
    bool ok = false;
    QString message;
    QList<DiscTocTrack> tracks;
};
AudioCdDisc readAudioCd(const QString &device);

// True when this session's Qt multimedia backend is GStreamer and `device`
// is the default CD drive, so cdda://<track> plays the right disc.
bool cdPrefersCddaUri(const QString &device);

// libcdio-paranoia stream of one track as a WAV QIODevice. The caller owns
// it. nullptr when paranoia is not linked or the drive cannot be opened.
// Play it with QMediaPlayer so the EQ, visualizer, and PCM tap still run.
QIODevice *openCdPcmStream(const QString &device, int startLsn, int lengthLsn, QString *error);

VideoDisc openVideoDisc(DiscKind kind, const QString &device);
