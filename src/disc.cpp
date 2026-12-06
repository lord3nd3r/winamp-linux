#include "disc.h"

#include <QAction>
#include <QByteArray>
#include <QFileInfo>
#include <QIODevice>
#include <QMutex>
#include <QMutexLocker>
#include <QObject>
#include <QPair>
#include <QUrlQuery>

#include <cstring>

#if defined(HAVE_CDIO)
#include <cdio/cdio.h>
#include <cdio/cdtext.h>
#include <cdio/device.h>
#include <cdio/track.h>
#endif

#if defined(HAVE_CDIO_PARANOIA)
#include <cdio/paranoia/cdda.h>
#include <cdio/paranoia/paranoia.h>
#endif

#if defined(HAVE_DVDNAV)
#include <dvdnav/dvdnav.h>
#include <cstdlib>
#endif

#if defined(HAVE_DVDREAD)
#include <dvdread/dvd_reader.h>
#endif

#if defined(HAVE_BLURAY)
#include <libbluray/bluray.h>
#endif

namespace {

#if defined(HAVE_CDIO)
QString textOrEmpty(const char *text) {
    if (!text || !text[0])
        return QString();
    return QString::fromUtf8(text);
}
#endif

QString fallbackTrackTitle(int number) {
    return QStringLiteral("Track %1").arg(number, 2, 10, QChar('0'));
}

QUrl discUrl(const QString &scheme, const QString &device, const QList<QPair<QString, QString>> &fields) {
    QUrl url;
    url.setScheme(scheme);
    url.setHost(QStringLiteral("local"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("dev"), device);
    for (const auto &field : fields)
        query.addQueryItem(field.first, field.second);
    url.setQuery(query);
    return url;
}

QString queryItem(const QUrl &url, const QString &key) {
    return QUrlQuery(url).queryItemValue(key, QUrl::FullyDecoded);
}

#if defined(HAVE_CDIO) || defined(HAVE_DVDREAD) || defined(HAVE_DVDNAV) || defined(HAVE_BLURAY)
bool qtMultimediaUsesGStreamer() {
    const QByteArray backend = qgetenv("QT_MEDIA_BACKEND");
    if (backend == "gstreamer")
        return true;
    if (backend == "ffmpeg" || backend == "darwin" || backend == "windows" || backend == "android")
        return false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return false;
#else
    return true;
#endif
}
#endif

#if defined(HAVE_CDIO)
QString defaultCdDevice() {
    char *device = cdio_get_default_device(nullptr);
    if (!device)
        return QString();
    const QString path = QString::fromLocal8Bit(device);
    cdio_free(device);
    return path;
}

bool sameDevice(const QString &a, const QString &b) {
    if (a.isEmpty() || b.isEmpty())
        return false;
    if (a == b)
        return true;
    const QFileInfo ia(a);
    const QFileInfo ib(b);
    if (!ia.exists() || !ib.exists())
        return false;
    return ia.canonicalFilePath() == ib.canonicalFilePath();
}
#endif

#if defined(HAVE_CDIO_PARANOIA)
class CdPcmDevice : public QIODevice {
public:
    CdPcmDevice(const QString &device, int startLsn, int lengthLsn, QObject *parent)
        : QIODevice(parent), m_device(device), m_start(startLsn), m_length(lengthLsn) {
        m_pcmBytes = qint64(lengthLsn) * CDIO_CD_FRAMESIZE_RAW;
        m_size = 44 + m_pcmBytes;
        writeWavHeader();
    }

    ~CdPcmDevice() override { closeDrive(); }

    QString error;

    bool open(OpenMode mode) override {
        if (!openDrive())
            return false;
        return QIODevice::open(mode);
    }

    void close() override {
        QIODevice::close();
        closeDrive();
    }

    bool isSequential() const override { return false; }
    qint64 size() const override { return m_size; }

    bool seek(qint64 offset) override {
        if (offset < 0 || offset > m_size)
            return false;
        QMutexLocker lock(&m_mutex);
        m_pos = offset;
        return QIODevice::seek(offset);
    }

protected:
    qint64 readData(char *data, qint64 maxSize) override {
        QMutexLocker lock(&m_mutex);
        qint64 written = 0;
        while (written < maxSize && m_pos < m_size) {
            if (m_pos < 44) {
                const int take = int(qMin(qint64(44 - m_pos), maxSize - written));
                memcpy(data + written, m_header.constData() + int(m_pos), size_t(take));
                written += take;
                m_pos += take;
                continue;
            }
            const qint64 pcm = m_pos - 44;
            const int index = int(pcm / CDIO_CD_FRAMESIZE_RAW);
            const int off = int(pcm % CDIO_CD_FRAMESIZE_RAW);
            if (index >= m_length || !fillSector(m_start + index))
                break;
            int take = CDIO_CD_FRAMESIZE_RAW - off;
            take = int(qMin(qint64(take), maxSize - written));
            take = int(qMin(qint64(take), m_size - m_pos));
            memcpy(data + written, m_sector.constData() + off, size_t(take));
            written += take;
            m_pos += take;
        }
        return written;
    }

    qint64 writeData(const char *, qint64) override { return -1; }

private:
    void writeWavHeader() {
        m_header = QByteArray(44, 0);
        auto put16 = [this](int at, quint16 value) {
            m_header[at] = char(value & 0xff);
            m_header[at + 1] = char((value >> 8) & 0xff);
        };
        auto put32 = [this](int at, quint32 value) {
            m_header[at] = char(value & 0xff);
            m_header[at + 1] = char((value >> 8) & 0xff);
            m_header[at + 2] = char((value >> 16) & 0xff);
            m_header[at + 3] = char((value >> 24) & 0xff);
        };
        memcpy(m_header.data(), "RIFF", 4);
        put32(4, quint32(qMin(m_size - 8, qint64(0xffffffff))));
        memcpy(m_header.data() + 8, "WAVE", 4);
        memcpy(m_header.data() + 12, "fmt ", 4);
        put32(16, 16);
        put16(20, 1);
        put16(22, 2);
        put32(24, 44100);
        put32(28, 44100 * 4);
        put16(32, 4);
        put16(34, 16);
        memcpy(m_header.data() + 36, "data", 4);
        put32(40, quint32(qMin(m_pcmBytes, qint64(0xffffffff))));
    }

    bool openDrive() {
        m_drive = cdio_cddap_identify(m_device.toLocal8Bit().constData(), CDDA_MESSAGE_FORGETIT, nullptr);
        if (!m_drive) {
            error = QStringLiteral("Could not open the CD drive for reading.");
            return false;
        }
        if (cdio_cddap_open(m_drive) < 0) {
            error = QStringLiteral("Could not open the CD drive for reading.");
            cdio_cddap_close(m_drive);
            m_drive = nullptr;
            return false;
        }
        m_paranoia = cdio_paranoia_init(m_drive);
        if (!m_paranoia) {
            error = QStringLiteral("Could not start CD audio reading.");
            cdio_cddap_close(m_drive);
            m_drive = nullptr;
            return false;
        }
        cdio_paranoia_modeset(m_paranoia, PARANOIA_MODE_DISABLE);
        return true;
    }

    void closeDrive() {
        if (m_paranoia) {
            cdio_paranoia_free(m_paranoia);
            m_paranoia = nullptr;
        }
        if (m_drive) {
            cdio_cddap_close(m_drive);
            m_drive = nullptr;
        }
        m_haveLsn = -1;
    }

    bool fillSector(int lsn) {
        if (!m_paranoia)
            return false;
        if (lsn == m_haveLsn)
            return true;
        if (lsn != m_nextLsn)
            cdio_paranoia_seek(m_paranoia, lsn, SEEK_SET);
        int16_t *samples = cdio_paranoia_read(m_paranoia, nullptr);
        if (!samples)
            return false;
        m_sector = QByteArray(reinterpret_cast<const char *>(samples), CDIO_CD_FRAMESIZE_RAW);
        m_haveLsn = lsn;
        m_nextLsn = lsn + 1;
        return true;
    }

    QString m_device;
    int m_start = 0;
    int m_length = 0;
    qint64 m_pcmBytes = 0;
    qint64 m_size = 0;
    qint64 m_pos = 0;
    QByteArray m_header;
    QByteArray m_sector;
    int m_haveLsn = -1;
    int m_nextLsn = -1;
    cdrom_drive_t *m_drive = nullptr;
    cdrom_paranoia_t *m_paranoia = nullptr;
    QMutex m_mutex;
};
#endif

#if defined(HAVE_DVDREAD)
QString dvdNeedsCss() {
    return QStringLiteral(
        "This DVD is encrypted or its title could not be read. "
        "Playback needs libdvdcss on the system. This player does not include decryption software.");
}
#endif

#if defined(HAVE_BLURAY)
QString blurayNeedsKeys() {
    return QStringLiteral(
        "This Blu-ray uses AACS. Playback needs libaacs and a key database on the system. "
        "This player does not include keys.");
}
#endif

#if defined(HAVE_DVDNAV)
QVector<qint64> chaptersFromDvdTimes(uint64_t *times, uint32_t count) {
    QVector<qint64> chapters;
    chapters.append(0);
    if (!times)
        return chapters;
    for (uint32_t i = 0; i < count; ++i) {
        const qint64 ms = qint64(times[i] / 90);
        if (ms > 0 && (chapters.isEmpty() || ms != chapters.last()))
            chapters.append(ms);
    }
    return chapters;
}
#endif

} // namespace

qint64 discSectorsToMs(int sectors) {
    if (sectors <= 0)
        return 0;
    return (qint64(sectors) * 1000) / 75;
}

QString discTrackLabel(const DiscTocTrack &track) {
    if (!track.performer.isEmpty() && !track.title.isEmpty())
        return track.performer + QStringLiteral(" - ") + track.title;
    if (!track.title.isEmpty())
        return track.title;
    return fallbackTrackTitle(track.number);
}

QList<DiscPlaylistRow> playlistFromAudioCd(const QString &device, const QList<DiscTocTrack> &tracks) {
    QList<DiscPlaylistRow> rows;
    for (const DiscTocTrack &track : tracks) {
        if (track.number <= 0 || track.lengthLsn <= 0)
            continue;
        DiscPlaylistRow row;
        row.label = discTrackLabel(track);
        row.durationMs = discSectorsToMs(track.lengthLsn);
        const QUrl url = discUrl(QStringLiteral("cd"), device, {
            {QStringLiteral("track"), QString::number(track.number)},
            {QStringLiteral("start"), QString::number(track.startLsn)},
            {QStringLiteral("length"), QString::number(track.lengthLsn)},
            {QStringLiteral("title"), track.title},
            {QStringLiteral("artist"), track.performer},
        });
        row.location = url.toString(QUrl::FullyEncoded);
        rows.append(row);
    }
    return rows;
}

bool isDiscLocation(const QString &location) {
    const QUrl url(location);
    if (url.host() != QLatin1String("local"))
        return false;
    const QString scheme = url.scheme().toLower();
    return scheme == QLatin1String("cd") || scheme == QLatin1String("dvd") || scheme == QLatin1String("bluray");
}

bool isCdTrackLocation(const QString &location) {
    const QUrl url(location);
    return url.scheme().compare(QLatin1String("cd"), Qt::CaseInsensitive) == 0 && url.host() == QLatin1String("local");
}

bool isVideoDiscLocation(const QString &location) {
    const QUrl url(location);
    if (url.host() != QLatin1String("local"))
        return false;
    const QString scheme = url.scheme().toLower();
    return scheme == QLatin1String("dvd") || scheme == QLatin1String("bluray");
}

DiscKind videoDiscKind(const QString &location) {
    const QUrl url(location);
    if (url.scheme().compare(QLatin1String("bluray"), Qt::CaseInsensitive) == 0)
        return DiscKind::BluRay;
    return DiscKind::Dvd;
}

CdTrackRef parseCdTrackUrl(const QString &location) {
    CdTrackRef ref;
    const QUrl url(location);
    if (!isCdTrackLocation(location))
        return ref;
    ref.device = queryItem(url, QStringLiteral("dev"));
    ref.track = queryItem(url, QStringLiteral("track")).toInt();
    ref.startLsn = queryItem(url, QStringLiteral("start")).toInt();
    ref.lengthLsn = queryItem(url, QStringLiteral("length")).toInt();
    DiscTocTrack track;
    track.number = ref.track;
    track.title = queryItem(url, QStringLiteral("title"));
    track.performer = queryItem(url, QStringLiteral("artist"));
    ref.label = discTrackLabel(track);
    ref.ok = !ref.device.isEmpty() && ref.track > 0 && ref.lengthLsn > 0;
    return ref;
}

QString discLocationLabel(const QString &location) {
    if (isCdTrackLocation(location))
        return parseCdTrackUrl(location).label;
    const QUrl url(location);
    const QString title = queryItem(url, QStringLiteral("title"));
    if (!title.isEmpty())
        return title;
    if (videoDiscKind(location) == DiscKind::BluRay)
        return QStringLiteral("Blu-ray");
    return QStringLiteral("DVD");
}

qint64 discLocationDurationMs(const QString &location) {
    if (!isCdTrackLocation(location))
        return 0;
    return discSectorsToMs(parseCdTrackUrl(location).lengthLsn);
}

DiscSupport discSupport() {
    DiscSupport support;
#if defined(HAVE_CDIO)
    support.audioCd = true;
#else
    support.audioCdReason = QStringLiteral("Audio CD support was built without libcdio.");
#endif
#if defined(HAVE_DVDREAD) || defined(HAVE_DVDNAV)
    support.dvd = true;
#else
    support.dvdReason = QStringLiteral("DVD support was built without libdvdread.");
#endif
#if defined(HAVE_BLURAY)
    support.bluray = true;
#else
    support.blurayReason = QStringLiteral("Blu-ray support was built without libbluray.");
#endif
    return support;
}

void configureDiscMenuAction(QAction *action, DiscKind kind) {
    if (!action)
        return;
    const DiscSupport support = discSupport();
    bool enabled = false;
    QString reason;
    switch (kind) {
    case DiscKind::AudioCd:
        enabled = support.audioCd;
        reason = support.audioCdReason;
        break;
    case DiscKind::Dvd:
        enabled = support.dvd;
        reason = support.dvdReason;
        break;
    case DiscKind::BluRay:
        enabled = support.bluray;
        reason = support.blurayReason;
        break;
    }
    action->setEnabled(enabled);
    if (!enabled)
        action->setToolTip(reason);
}

QList<OpticalDrive> opticalDrives() {
    QList<OpticalDrive> drives;
#if defined(HAVE_CDIO)
    char **list = cdio_get_devices(DRIVER_DEVICE);
    if (list) {
        for (int i = 0; list[i]; ++i) {
            OpticalDrive drive;
            drive.device = QString::fromLocal8Bit(list[i]);
            drive.label = drive.device;
            if (!drive.device.isEmpty())
                drives.append(drive);
        }
        cdio_free_device_list(list);
    }
#endif
    if (drives.isEmpty()) {
        const QStringList fallback = {QStringLiteral("/dev/cdrom"), QStringLiteral("/dev/dvd"),
                                      QStringLiteral("/dev/sr0"), QStringLiteral("/dev/sr1")};
        for (const QString &path : fallback) {
            if (QFileInfo(path).exists())
                drives.append(OpticalDrive{path, path});
        }
    }
    return drives;
}

AudioCdDisc readAudioCd(const QString &device) {
    AudioCdDisc disc;
#if !defined(HAVE_CDIO)
    Q_UNUSED(device);
    disc.message = QStringLiteral("Audio CD support was built without libcdio.");
    return disc;
#else
    if (device.isEmpty()) {
        disc.message = QStringLiteral("No optical drive was found.");
        return disc;
    }
    CdIo_t *cdio = cdio_open(device.toLocal8Bit().constData(), DRIVER_UNKNOWN);
    if (!cdio) {
        disc.message = QStringLiteral("Could not open the disc. Is an audio CD in the drive?");
        return disc;
    }
    const track_t first = cdio_get_first_track_num(cdio);
    const track_t last = cdio_get_last_track_num(cdio);
    if (first == CDIO_INVALID_TRACK || last == CDIO_INVALID_TRACK || last < first) {
        cdio_destroy(cdio);
        disc.message = QStringLiteral("This disc has no audio tracks.");
        return disc;
    }
    const cdtext_t *text = cdio_get_cdtext(cdio);
    for (track_t track = first; track <= last; ++track) {
        if (cdio_get_track_format(cdio, track) != TRACK_FORMAT_AUDIO)
            continue;
        const lsn_t start = cdio_get_track_lsn(cdio, track);
        const lsn_t end = cdio_get_track_last_lsn(cdio, track);
        if (start == CDIO_INVALID_LSN || end == CDIO_INVALID_LSN || end < start)
            continue;
        DiscTocTrack row;
        row.number = int(track);
        row.startLsn = int(start);
        row.lengthLsn = int(end - start + 1);
        if (text) {
            row.title = textOrEmpty(cdtext_get_const(text, CDTEXT_FIELD_TITLE, track));
            row.performer = textOrEmpty(cdtext_get_const(text, CDTEXT_FIELD_PERFORMER, track));
            if (row.performer.isEmpty())
                row.performer = textOrEmpty(cdtext_get_const(text, CDTEXT_FIELD_PERFORMER, 0));
        }
        disc.tracks.append(row);
    }
    cdio_destroy(cdio);
    if (disc.tracks.isEmpty()) {
        disc.message = QStringLiteral("This disc has no audio tracks.");
        return disc;
    }
    disc.ok = true;
    return disc;
#endif
}

bool cdPrefersCddaUri(const QString &device) {
#if !defined(HAVE_CDIO)
    Q_UNUSED(device);
    return false;
#else
    if (!qtMultimediaUsesGStreamer())
        return false;
    return sameDevice(device, defaultCdDevice()) || sameDevice(device, QStringLiteral("/dev/cdrom"))
        || sameDevice(device, QStringLiteral("/dev/dvd"));
#endif
}

QIODevice *openCdPcmStream(const QString &device, int startLsn, int lengthLsn, QString *error) {
#if !defined(HAVE_CDIO_PARANOIA)
    Q_UNUSED(device);
    Q_UNUSED(startLsn);
    Q_UNUSED(lengthLsn);
    if (error)
        *error = QStringLiteral(
            "This build has no libcdio-paranoia. Audio CD playback on this backend needs it "
            "when cdda:// is not available.");
    return nullptr;
#else
    if (lengthLsn <= 0) {
        if (error)
            *error = QStringLiteral("This CD track has no audio sectors.");
        return nullptr;
    }
    auto *stream = new CdPcmDevice(device, startLsn, lengthLsn, nullptr);
    if (!stream->open(QIODevice::ReadOnly)) {
        if (error)
            *error = stream->error.isEmpty()
                         ? QStringLiteral("Could not read audio from the CD.")
                         : stream->error;
        delete stream;
        return nullptr;
    }
    return stream;
#endif
}

VideoDisc openVideoDisc(DiscKind kind, const QString &device) {
    VideoDisc disc;
    if (device.isEmpty()) {
        disc.message = QStringLiteral("No optical drive was found.");
        return disc;
    }
    if (kind == DiscKind::Dvd) {
#if !defined(HAVE_DVDREAD) && !defined(HAVE_DVDNAV)
        disc.message = discSupport().dvdReason;
        return disc;
#else
        int title = 1;
        bool sawDisc = false;
#if defined(HAVE_DVDNAV)
        dvdnav_t *nav = nullptr;
        if (dvdnav_open(&nav, device.toLocal8Bit().constData()) == DVDNAV_STATUS_OK && nav) {
            sawDisc = true;
            int32_t titles = 0;
            dvdnav_get_number_of_titles(nav, &titles);
            uint64_t best = 0;
            for (int32_t number = 1; number <= titles; ++number) {
                uint64_t *times = nullptr;
                uint64_t duration = 0;
                const uint32_t count = dvdnav_describe_title_chapters(nav, number, &times, &duration);
                if (duration >= best) {
                    best = duration;
                    title = int(number);
                    disc.chaptersMs = chaptersFromDvdTimes(times, count);
                }
                std::free(times);
            }
            dvdnav_close(nav);
        }
#endif
#if defined(HAVE_DVDREAD)
        dvd_reader_t *reader = DVDOpen(device.toLocal8Bit().constData());
        if (reader) {
            sawDisc = true;
            dvd_file_t *file = DVDOpenFile(reader, title, DVD_READ_TITLE_VOBS);
            unsigned char block[2048];
            const ssize_t read = file ? DVDReadBlocks(file, 0, 1, block) : -1;
            if (file)
                DVDCloseFile(file);
            DVDClose(reader);
            if (read < 1) {
                disc.encrypted = true;
                disc.message = dvdNeedsCss();
                return disc;
            }
        }
#endif
        if (!sawDisc) {
            disc.message = QStringLiteral("Could not open this disc as a DVD.");
            return disc;
        }
        disc.ok = true;
        disc.label = QStringLiteral("DVD title %1").arg(title);
        const bool defaultDrive = qtMultimediaUsesGStreamer() && cdPrefersCddaUri(device);
        disc.backendUrl = defaultDrive ? QStringLiteral("dvd://%1").arg(title)
                                       : QStringLiteral("dvd://%1%2").arg(title).arg(device);
        return disc;
#endif
    }

#if !defined(HAVE_BLURAY)
    disc.message = discSupport().blurayReason;
    return disc;
#else
    BLURAY *bd = bd_open(device.toLocal8Bit().constData(), nullptr);
    if (!bd) {
        disc.message = QStringLiteral("Could not open this disc as a Blu-ray.");
        return disc;
    }
    const BLURAY_DISC_INFO *info = bd_get_disc_info(bd);
    if (info && info->aacs_detected && !info->aacs_handled) {
        disc.encrypted = true;
        disc.message = blurayNeedsKeys();
        bd_close(bd);
        return disc;
    }
    if (info && info->bdplus_detected && !info->bdplus_handled) {
        disc.encrypted = true;
        disc.message = QStringLiteral(
            "This Blu-ray uses BD+. Playback needs libbdplus on the system. "
            "This player does not include decryption software.");
        bd_close(bd);
        return disc;
    }
    const uint32_t count = bd_get_titles(bd, TITLES_RELEVANT, 60);
    uint64_t best = 0;
    uint32_t bestIndex = 0;
    QVector<qint64> chapters;
    for (uint32_t i = 0; i < count; ++i) {
        BLURAY_TITLE_INFO *title = bd_get_title_info(bd, i, 0);
        if (!title)
            continue;
        if (title->duration >= best) {
            best = title->duration;
            bestIndex = i;
            chapters.clear();
            chapters.append(0);
            for (uint32_t c = 0; c < title->chapter_count; ++c) {
                const qint64 ms = qint64(title->chapters[c].start / 90);
                if (ms > 0 && ms != chapters.last())
                    chapters.append(ms);
            }
        }
        bd_free_title_info(title);
    }
    bd_close(bd);
    if (count == 0 || best == 0) {
        disc.encrypted = info && info->aacs_detected;
        disc.message = disc.encrypted
                           ? blurayNeedsKeys()
                           : QStringLiteral("This Blu-ray has no playable title.");
        return disc;
    }
    Q_UNUSED(bestIndex);
    disc.ok = true;
    disc.label = QStringLiteral("Blu-ray");
    disc.chaptersMs = chapters;
    QUrl url;
    url.setScheme(QStringLiteral("bluray"));
    url.setPath(device);
    disc.backendUrl = url.toString(QUrl::FullyEncoded);
    return disc;
#endif
}
