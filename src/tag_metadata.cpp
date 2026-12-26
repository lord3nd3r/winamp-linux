// tag_metadata.cpp — TagLib read/write for classic Winamp 2.x ID3 workflow
#include "tag_metadata.h"
#include "chiptune_player.h"

#include <QFileInfo>
#include <QFile>
#include <QUrl>
#include <QtGlobal>

#include <taglib.h>
#include <fileref.h>
#include <tag.h>
#include <mpegfile.h>
#include <id3v2tag.h>
#include <id3v1tag.h>
#include <id3v1genres.h>
#include <flacfile.h>
#include <vorbisfile.h>
#include <mp4file.h>
#include <wavfile.h>
#include <aifffile.h>
#include <audioproperties.h>
#include <tstring.h>
#include <tfile.h>

// ID3v2::Version and File::StripTags arrived in TagLib 1.12. 1.11 only has
// the int/bool save() overload.
#if TAGLIB_MAJOR_VERSION > 1 || (TAGLIB_MAJOR_VERSION == 1 && TAGLIB_MINOR_VERSION >= 12)
#  include <id3v2.h>
#endif
#if TAGLIB_MAJOR_VERSION >= 2
#  include <tpropertymap.h>
#endif

// Optional formats — available in TagLib 1.x/2.x depending on build
#if __has_include(<opusfile.h>)
#  include <opusfile.h>
#  define WINAMP_HAS_TAGLIB_OPUS 1
#endif
#if __has_include(<oggflacfile.h>)
#  include <oggflacfile.h>
#  define WINAMP_HAS_TAGLIB_OGGFLAC 1
#endif

namespace {

bool isRemoteLocation(const QString &value) {
    QUrl url = QUrl::fromUserInput(value.trimmed());
    if (!url.isValid() || url.isLocalFile() || url.scheme().isEmpty())
        return false;
    const QString scheme = url.scheme().toLower();
    return scheme == QLatin1String("http") || scheme == QLatin1String("https")
        || scheme == QLatin1String("icy") || scheme == QLatin1String("ftp");
}

QString remoteLabel(const QString &value) {
    QUrl url = QUrl::fromUserInput(value.trimmed());
    if (url.isValid() && !url.isLocalFile() && !url.scheme().isEmpty()) {
        QString label = url.fileName();
        if (label.isEmpty()) label = url.host();
        if (label.isEmpty()) label = value;
        return label;
    }
    return QFileInfo(value).fileName();
}

TagLib::String toTString(const QString &s) {
    if (s.isEmpty())
        return TagLib::String();
    const QByteArray utf8 = s.toUtf8();
    return TagLib::String(utf8.constData(), TagLib::String::UTF8);
}

QString fromTString(const TagLib::String &s) {
    if (s.isEmpty())
        return QString();
    return QString::fromUtf8(s.toCString(true));
}

void applyTagFields(TagLib::Tag *tag, const MediaTags &tags) {
    if (!tag)
        return;
    tag->setTitle(toTString(tags.title));
    tag->setArtist(toTString(tags.artist));
    tag->setAlbum(toTString(tags.album));
    tag->setComment(toTString(tags.comment));
    tag->setGenre(toTString(tags.genre));
    bool ok = false;
    const unsigned int year = tags.year.trimmed().toUInt(&ok);
    tag->setYear(ok ? year : 0);
    tag->setTrack(tags.track > 0 ? static_cast<unsigned int>(tags.track) : 0);
}

// ID3v1 is ISO-8859-1. TagLib's default StringHandler writes no bytes for a
// field when any code point is outside that set, which wipes the Latin-1
// prefix of a mixed string. Map the rest to '?' and cut to the on-disk limit
// (one byte per Latin-1 character) before the field is stored.
QString id3v1Text(const QString &value, int maxBytes) {
    QString out;
    out.reserve(qMin(value.size(), maxBytes));
    int bytes = 0;
    for (int i = 0; i < value.size() && bytes < maxBytes; ++i) {
        const QChar ch = value.at(i);
        if (ch.isHighSurrogate()) {
            if (i + 1 < value.size() && value.at(i + 1).isLowSurrogate())
                ++i;
            out.append(QLatin1Char('?'));
            ++bytes;
            continue;
        }
        out.append(ch.unicode() > 0xFF ? QLatin1Char('?') : ch);
        ++bytes;
    }
    return out;
}

void applyId3v1Fields(TagLib::ID3v1::Tag *tag, const MediaTags &tags) {
    if (!tag)
        return;
    MediaTags trimmed = tags;
    trimmed.title = id3v1Text(tags.title, 30);
    trimmed.artist = id3v1Text(tags.artist, 30);
    trimmed.album = id3v1Text(tags.album, 30);
    // TagLib renders every ID3v1 tag as v1.1: 28-byte comment, NUL, track.
    // A 30-character comment would lose its last two characters on write.
    trimmed.comment = id3v1Text(tags.comment, 28);
    bool yearOk = false;
    const unsigned int year = tags.year.trimmed().toUInt(&yearOk);
    // The year field is four characters. 10000 would be stored as "1000".
    if (!yearOk || year == 0 || year > 9999)
        trimmed.year.clear();
    // Track is a single byte; 0 means unset. Don't saturate to 255.
    if (tags.track < 1 || tags.track > 255)
        trimmed.track = 0;
    applyTagFields(tag, trimmed);
}

MediaTags extractTagFields(const TagLib::Tag *tag) {
    MediaTags out;
    if (!tag)
        return out;
    out.title = fromTString(tag->title()).trimmed();
    out.artist = fromTString(tag->artist()).trimmed();
    out.album = fromTString(tag->album()).trimmed();
    out.comment = fromTString(tag->comment()).trimmed();
    out.genre = fromTString(tag->genre()).trimmed();
    if (tag->year() > 0)
        out.year = QString::number(tag->year());
    out.track = static_cast<int>(tag->track());
    out.valid = true;
    return out;
}

// Prefer ID3v2 over ID3v1 when both exist (Winamp shows the richer set).
MediaTags readMpegTags(TagLib::MPEG::File &mpeg) {
    if (mpeg.hasID3v2Tag() && mpeg.ID3v2Tag())
        return extractTagFields(mpeg.ID3v2Tag());
    if (mpeg.hasID3v1Tag() && mpeg.ID3v1Tag())
        return extractTagFields(mpeg.ID3v1Tag());
    if (mpeg.tag())
        return extractTagFields(mpeg.tag());
    MediaTags empty;
    empty.valid = true; // file opened; tags simply empty
    return empty;
}

bool writeMpegTags(TagLib::MPEG::File &mpeg, const MediaTags &tags) {
    // Winamp 2.x writes both tags. ID3v2.3 (UTF-16) is the default: a lot of
    // older players and hardware reject v2.4. ID3v1 gets a Latin-1 prefix.
    // Do not duplicate — that copies the full v2 strings back onto v1.
    TagLib::ID3v2::Tag *v2 = mpeg.ID3v2Tag(true);
    TagLib::ID3v1::Tag *v1 = mpeg.ID3v1Tag(true);
    // v2.3 stores the year in TYER, which is four digits. 10000 would be
    // written back as 1000, so leave the frame unset instead.
    MediaTags stored = tags;
    bool yearOk = false;
    const unsigned int year = tags.year.trimmed().toUInt(&yearOk);
    if (yearOk && year > 9999)
        stored.year.clear();
    applyTagFields(v2, stored);
    applyId3v1Fields(v1, stored);
#if TAGLIB_MAJOR_VERSION > 1 || (TAGLIB_MAJOR_VERSION == 1 && TAGLIB_MINOR_VERSION >= 12)
    return mpeg.save(TagLib::MPEG::File::AllTags,
                     TagLib::File::StripOthers,
                     TagLib::ID3v2::v3,
                     TagLib::File::DoNotDuplicate);
#else
    // TagLib 1.11: save(tags, stripOthers, id3v2Version, duplicateTags).
    // Version 3 is ID3v2.3. This overload is not deprecated on 1.11.
    return mpeg.save(TagLib::MPEG::File::AllTags, true, 3, false);
#endif
}

QString fileSuffix(const QString &path) {
    QString clean = path.trimmed();
    const int hash = clean.indexOf(QLatin1Char('#'));
    if (hash >= 0)
        clean.truncate(hash);
    const int query = clean.indexOf(QLatin1Char('?'));
    if (query >= 0)
        clean.truncate(query);
    return QFileInfo(clean).suffix().toLower();
}

bool suffixIn(const QString &path, const QStringList &suffixes) {
    return suffixes.contains(fileSuffix(path));
}

QString formatFromMimeOrExt(const QString &path, TagLib::File *file) {
    if (dynamic_cast<TagLib::MPEG::File *>(file))
        return QStringLiteral("MPEG");
    if (dynamic_cast<TagLib::FLAC::File *>(file))
        return QStringLiteral("FLAC");
    if (dynamic_cast<TagLib::Ogg::Vorbis::File *>(file))
        return QStringLiteral("Ogg Vorbis");
#if WINAMP_HAS_TAGLIB_OGGFLAC
    if (dynamic_cast<TagLib::Ogg::FLAC::File *>(file))
        return QStringLiteral("Ogg FLAC");
#endif
#if WINAMP_HAS_TAGLIB_OPUS
    if (dynamic_cast<TagLib::Ogg::Opus::File *>(file))
        return QStringLiteral("Opus");
#endif
    if (dynamic_cast<TagLib::MP4::File *>(file))
        return QStringLiteral("MP4/AAC");
    if (dynamic_cast<TagLib::RIFF::WAV::File *>(file))
        return QStringLiteral("WAV");
    if (dynamic_cast<TagLib::RIFF::AIFF::File *>(file))
        return QStringLiteral("AIFF");
    const QString ext = QFileInfo(path).suffix().toUpper();
    return ext.isEmpty() ? QStringLiteral("Unknown") : ext;
}

} // namespace

namespace TagMetadata {

bool canTagFile(const QString &filePath) {
    if (filePath.isEmpty() || isRemoteLocation(filePath))
        return false;
    QFileInfo fi(filePath);
    return fi.exists() && fi.isFile() && fi.isReadable();
}

bool isVideoContainer(const QString &filePath) {
    return suffixIn(filePath, {
        QStringLiteral("avi"), QStringLiteral("mkv"), QStringLiteral("mp4"),
        QStringLiteral("m4v"), QStringLiteral("webm"), QStringLiteral("mov"),
        QStringLiteral("mpg"), QStringLiteral("mpeg"), QStringLiteral("wmv"),
        QStringLiteral("ogv")
    });
}

bool isMpegAudioFile(const QString &filePath) {
    return suffixIn(filePath, {
        QStringLiteral("mp3"), QStringLiteral("mp2"), QStringLiteral("mpa")
    });
}

bool isKnownAudioFile(const QString &filePath) {
    if (isMpegAudioFile(filePath))
        return true;
    return suffixIn(filePath, {
        QStringLiteral("wav"), QStringLiteral("flac"), QStringLiteral("ogg"),
        QStringLiteral("oga"), QStringLiteral("opus"), QStringLiteral("m4a"),
        QStringLiteral("aac"), QStringLiteral("wma"), QStringLiteral("aiff"),
        QStringLiteral("aif"), QStringLiteral("aifc"), QStringLiteral("wv")
    });
}

MediaTags readTags(const QString &filePath) {
    MediaTags out;
    if (!canTagFile(filePath) || isVideoContainer(filePath))
        return out;
    if (Chiptune::isChiptuneFile(filePath)) {
        const Chiptune::Metadata meta = Chiptune::probeMetadata(filePath);
        if (meta.valid) {
            out.valid = true;
            out.title = meta.title;
            out.artist = meta.artist;
            out.album = meta.album;
        }
        return out;
    }
    if (!isKnownAudioFile(filePath))
        return out;

    const QByteArray pathUtf8 = QFile::encodeName(filePath);
    TagLib::FileName fn(pathUtf8.constData());

    // Tags only. Duration is read elsewhere, so do not scan audio frames.
    if (isMpegAudioFile(filePath)) {
        TagLib::MPEG::File mpeg(fn, false);
        if (mpeg.isValid())
            return readMpegTags(mpeg);
        return out;
    }

    TagLib::FileRef ref(fn, false);
    if (ref.isNull() || !ref.tag())
        return out;
    out = extractTagFields(ref.tag());
    return out;
}

bool writeTags(const QString &filePath, const MediaTags &tags, QString *errorOut) {
    if (!canTagFile(filePath)) {
        if (errorOut)
            *errorOut = QStringLiteral("File is missing, remote, or unreadable.");
        return false;
    }
    if (!QFileInfo(filePath).isWritable()) {
        if (errorOut)
            *errorOut = QStringLiteral("File is not writable.");
        return false;
    }

    if (Chiptune::isChiptuneFile(filePath)) {
        if (errorOut)
            *errorOut = QStringLiteral("Tag editing is not supported for chiptune/tracker files.");
        return false;
    }
    if (isVideoContainer(filePath) || !isKnownAudioFile(filePath)) {
        if (errorOut)
            *errorOut = QStringLiteral("Unsupported or unreadable audio format.");
        return false;
    }

    const QByteArray pathUtf8 = QFile::encodeName(filePath);
    TagLib::FileName fn(pathUtf8.constData());

    if (isMpegAudioFile(filePath)) {
        TagLib::MPEG::File mpeg(fn, false);
        if (!mpeg.isValid()) {
            if (errorOut)
                *errorOut = QStringLiteral("Failed to save MPEG ID3 tags.");
            return false;
        }
        if (!writeMpegTags(mpeg, tags)) {
                if (errorOut)
                    *errorOut = QStringLiteral("Failed to save MPEG ID3 tags.");
                return false;
            }
        return true;
    }

    TagLib::FileRef ref(fn, false);
    if (ref.isNull() || !ref.tag()) {
        if (errorOut)
            *errorOut = QStringLiteral("Unsupported or unreadable audio format.");
        return false;
    }
    applyTagFields(ref.tag(), tags);
    if (!ref.save()) {
        if (errorOut)
            *errorOut = QStringLiteral("TagLib failed to write tags.");
        return false;
    }
    return true;
}

bool stripTags(const QString &filePath, QString *errorOut) {
    if (!canTagFile(filePath)) {
        if (errorOut)
            *errorOut = QStringLiteral("File is missing, remote, or unreadable.");
        return false;
    }
    if (!QFileInfo(filePath).isWritable()) {
        if (errorOut)
            *errorOut = QStringLiteral("File is not writable.");
        return false;
    }

    if (Chiptune::isChiptuneFile(filePath)) {
        if (errorOut)
            *errorOut = QStringLiteral("Tag editing is not supported for chiptune/tracker files.");
        return false;
    }
    if (isVideoContainer(filePath) || !isKnownAudioFile(filePath)) {
        if (errorOut)
            *errorOut = QStringLiteral("Unsupported or unreadable audio format.");
        return false;
    }

    const QByteArray pathUtf8 = QFile::encodeName(filePath);
    TagLib::FileName fn(pathUtf8.constData());

    if (isMpegAudioFile(filePath)) {
        TagLib::MPEG::File mpeg(fn, false);
        if (!mpeg.isValid()) {
            if (errorOut)
                *errorOut = QStringLiteral("Failed to strip ID3 tags.");
            return false;
        }
        mpeg.strip(TagLib::MPEG::File::AllTags);
        if (!mpeg.save()) {
            if (errorOut)
                *errorOut = QStringLiteral("Failed to strip ID3 tags.");
            return false;
        }
        return true;
    }

    // Generic: clear fields and save.
    TagLib::FileRef ref(fn, false);
    if (ref.isNull() || !ref.tag()) {
        if (errorOut)
            *errorOut = QStringLiteral("Unsupported or unreadable audio format.");
        return false;
    }
    MediaTags empty;
    empty.valid = true;
    applyTagFields(ref.tag(), empty);
    if (!ref.save()) {
        if (errorOut)
            *errorOut = QStringLiteral("Failed to clear tags.");
        return false;
    }
    return true;
}

MediaAudioInfo readAudioInfo(const QString &filePath) {
    MediaAudioInfo info;
    if (!canTagFile(filePath) || isVideoContainer(filePath))
        return info;
    if (Chiptune::isChiptuneFile(filePath)) {
        const Chiptune::Metadata meta = Chiptune::probeMetadata(filePath);
        if (meta.valid) {
            info.valid = true;
            info.format = meta.format;
            info.lengthSeconds = static_cast<int>(meta.durationMs / 1000);
            info.sampleRate = meta.sampleRate;
            info.channels = meta.channels;
            info.details = meta.format;
        }
        return info;
    }
    if (!isKnownAudioFile(filePath))
        return info;

    const QByteArray pathUtf8 = QFile::encodeName(filePath);
    TagLib::FileName fn(pathUtf8.constData());

    TagLib::FileRef ref(fn, true, TagLib::AudioProperties::Fast);
    if (ref.isNull() || !ref.file())
        return info;

    info.format = formatFromMimeOrExt(filePath, ref.file());
    info.valid = true;

    if (auto *mpeg = dynamic_cast<TagLib::MPEG::File *>(ref.file())) {
        info.hasId3v1 = mpeg->hasID3v1Tag();
        info.hasId3v2 = mpeg->hasID3v2Tag();
        info.details = QStringLiteral("MPEG audio");
    }

    if (TagLib::AudioProperties *props = ref.audioProperties()) {
#if TAGLIB_MAJOR_VERSION >= 2
        info.lengthSeconds = props->lengthInSeconds();
#else
        info.lengthSeconds = props->length();
#endif
        info.bitrateKbps = props->bitrate();
        info.sampleRate = props->sampleRate();
        info.channels = props->channels();
    }
    return info;
}

qint64 mediaLengthMs(const QString &filePath) {
    if (!canTagFile(filePath) || isVideoContainer(filePath))
        return 0;
    if (Chiptune::isChiptuneFile(filePath)) {
        const Chiptune::Metadata meta = Chiptune::probeMetadata(filePath);
        return meta.valid && meta.durationMs > 0 ? meta.durationMs : 0;
    }
    if (!isKnownAudioFile(filePath))
        return 0;

    const QByteArray pathUtf8 = QFile::encodeName(filePath);
    TagLib::FileName fn(pathUtf8.constData());
    // Fast: playlist totals only need a header estimate, not a full VBR scan.
    TagLib::FileRef ref(fn, true, TagLib::AudioProperties::Fast);
    if (ref.isNull() || !ref.audioProperties())
        return 0;

    TagLib::AudioProperties *props = ref.audioProperties();
#if TAGLIB_MAJOR_VERSION >= 2
    const int ms = props->lengthInMilliseconds();
#elif (TAGLIB_MAJOR_VERSION == 1 && TAGLIB_MINOR_VERSION >= 10)
    const int ms = props->lengthInMilliseconds();
#else
    const int ms = props->length() * 1000;
#endif
    return ms > 0 ? static_cast<qint64>(ms) : 0;
}

QStringList id3v1Genres() {
    QStringList list;
    const TagLib::StringList genres = TagLib::ID3v1::genreList();
    for (const auto &g : genres)
        list.append(fromTString(g));
    return list;
}

QString displayTitle(const MediaTags &tags, const QString &filePathFallback) {
    if (tags.valid) {
        if (!tags.artist.isEmpty() && !tags.title.isEmpty())
            return tags.artist + QStringLiteral(" - ") + tags.title;
        if (!tags.title.isEmpty())
            return tags.title;
        if (!tags.artist.isEmpty())
            return tags.artist;
    }
    if (isRemoteLocation(filePathFallback))
        return remoteLabel(filePathFallback);
    return QFileInfo(filePathFallback).completeBaseName();
}

QString displayTitle(const QString &filePath) {
    if (isRemoteLocation(filePath))
        return remoteLabel(filePath);
    return displayTitle(readTags(filePath), filePath);
}

QString sortTitleKey(const QString &filePath) {
    if (isRemoteLocation(filePath))
        return remoteLabel(filePath).toLower();
    const MediaTags t = readTags(filePath);
    if (t.valid && (!t.artist.isEmpty() || !t.title.isEmpty())) {
        return (t.artist + QLatin1Char('\x1f') + t.title).toLower();
    }
    return QFileInfo(filePath).completeBaseName().toLower();
}

} // namespace TagMetadata
