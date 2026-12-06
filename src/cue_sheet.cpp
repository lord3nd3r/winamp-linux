#include "cue_sheet.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QRegularExpression>

static bool utf8Ok(const QByteArray &bytes) {
    int i = 0;
    const int n = bytes.size();
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        int need = 0;
        if (c <= 0x7F) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0 && c >= 0xC2) {
            need = 1;
        } else if ((c & 0xF0) == 0xE0) {
            need = 2;
        } else if ((c & 0xF8) == 0xF0 && c <= 0xF4) {
            need = 3;
        } else {
            return false;
        }
        if (i + need >= n)
            return false;
        for (int j = 1; j <= need; ++j) {
            if ((static_cast<unsigned char>(bytes[i + j]) & 0xC0) != 0x80)
                return false;
        }
        i += 1 + need;
    }
    return true;
}

static QString decodeCueText(const QByteArray &bytes) {
    if (utf8Ok(bytes))
        return QString::fromUtf8(bytes);
    return QString::fromLatin1(bytes);
}

static QString unquote(QString token) {
    token = token.trimmed();
    if (token.size() >= 2 && token.front() == '"' && token.back() == '"')
        return token.mid(1, token.size() - 2);
    return token;
}

static QString commandWord(const QString &line, QString *rest) {
    int i = 0;
    while (i < line.size() && line[i].isSpace())
        ++i;
    int start = i;
    while (i < line.size() && !line[i].isSpace())
        ++i;
    if (rest)
        *rest = line.mid(i).trimmed();
    return line.mid(start, i - start).toUpper();
}

static bool parseIndex(const QString &text, qint64 *ms) {
    const QStringList parts = text.split(':');
    if (parts.size() != 3)
        return false;
    bool ok1 = false, ok2 = false, ok3 = false;
    const int mm = parts[0].toInt(&ok1);
    const int ss = parts[1].toInt(&ok2);
    const int ff = parts[2].toInt(&ok3);
    if (!ok1 || !ok2 || !ok3 || ss < 0 || ss > 59 || ff < 0 || ff > 74 || mm < 0)
        return false;
    *ms = qint64(mm) * 60000 + qint64(ss) * 1000 + (qint64(ff) * 1000) / 75;
    return true;
}

bool parseCueSheet(const QByteArray &data, const QString &cuePath, CueSheet *out, QString *error) {
    if (!out)
        return false;
    *out = CueSheet();
    const QString text = decodeCueText(data);
    const QString cueDir = QFileInfo(cuePath).absolutePath();
    QString currentFile;
    QString albumPerformer;
    QString albumTitle;
    CueTrack current;
    bool inTrack = false;
    bool sawIndex01 = false;

    const auto flush = [&]() {
        if (!inTrack)
            return;
        if (current.audioFile.isEmpty())
            current.audioFile = currentFile;
        if (current.performer.isEmpty())
            current.performer = albumPerformer;
        if (current.title.isEmpty())
            current.title = albumTitle;
        out->tracks.append(current);
        current = CueTrack();
        inTrack = false;
        sawIndex01 = false;
    };

    const QStringList lines = text.split(QRegularExpression("\r\n|\n|\r"));
    for (QString raw : lines) {
        if (!raw.isEmpty() && raw.at(0) == QChar(0xFEFF))
            raw = raw.mid(1);
        QString rest;
        const QString cmd = commandWord(raw, &rest);
        if (cmd.isEmpty() || cmd == "REM" || cmd == "CATALOG" || cmd == "CDTEXTFILE" ||
            cmd == "FLAGS" || cmd == "ISRC" || cmd == "PREGAP" || cmd == "POSTGAP" ||
            cmd == "SONGWRITER")
            continue;
        if (cmd == "PERFORMER") {
            const QString value = unquote(rest);
            if (inTrack)
                current.performer = value;
            else
                albumPerformer = value;
        } else if (cmd == "TITLE") {
            const QString value = unquote(rest);
            if (inTrack)
                current.title = value;
            else
                albumTitle = value;
        } else if (cmd == "FILE") {
            flush();
            QString name = rest;
            const int wave = name.lastIndexOf(QLatin1String(" WAVE"), -1, Qt::CaseInsensitive);
            if (wave > 0)
                name = name.left(wave);
            else {
                const int sp = name.lastIndexOf(' ');
                if (sp > 0)
                    name = name.left(sp);
            }
            name = unquote(name);
            QFileInfo fi(name);
            currentFile = fi.isAbsolute() ? fi.absoluteFilePath()
                                          : QDir(cueDir).absoluteFilePath(name);
        } else if (cmd == "TRACK") {
            flush();
            inTrack = true;
            current.audioFile = currentFile;
            sawIndex01 = false;
        } else if (cmd == "INDEX" && inTrack) {
            const QStringList bits = rest.split(' ', Qt::SkipEmptyParts);
            if (bits.size() < 2)
                continue;
            qint64 ms = 0;
            if (!parseIndex(bits[1], &ms))
                continue;
            if (bits[0] == "01" || (bits[0] == "00" && !sawIndex01)) {
                current.startMs = ms;
                if (bits[0] == "01")
                    sawIndex01 = true;
            }
        }
    }
    flush();
    out->audioFile = currentFile;
    out->performer = albumPerformer;
    out->title = albumTitle;
    if (out->tracks.isEmpty()) {
        if (error)
            *error = QStringLiteral("cue sheet has no tracks");
        return false;
    }
    for (int i = 0; i < out->tracks.size(); ++i) {
        out->tracks[i].endMs = -1;
        for (int j = i + 1; j < out->tracks.size(); ++j) {
            if (out->tracks[j].audioFile == out->tracks[i].audioFile) {
                out->tracks[i].endMs = out->tracks[j].startMs;
                break;
            }
        }
    }
    return true;
}

bool loadCueSheetFile(const QString &cuePath, CueSheet *out, QString *error) {
    QFile file(cuePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("could not open cue sheet");
        return false;
    }
    return parseCueSheet(file.readAll(), cuePath, out, error);
}

QString matchingCueForAudio(const QString &audioPath) {
    const QFileInfo fi(audioPath);
    if (!fi.exists() || fi.suffix().compare(QLatin1String("cue"), Qt::CaseInsensitive) == 0)
        return QString();
    const QString cue = fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName() + QLatin1String(".cue");
    return QFile::exists(cue) ? cue : QString();
}

bool isCuePath(const QString &path) {
    return path.endsWith(QLatin1String(".cue"), Qt::CaseInsensitive);
}
