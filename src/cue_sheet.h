#pragma once

#include <QString>
#include <QVector>

// One playable range inside a cue sheet's audio file.
struct CueTrack {
    QString audioFile;
    QString title;
    QString performer;
    qint64 startMs = 0;
    qint64 endMs = -1; // <0 means play through to the end of the file
};

struct CueSheet {
    QString audioFile;
    QString title;
    QString performer;
    QVector<CueTrack> tracks;
};

// INDEX 01 mm:ss:ff (75 frames per second). UTF-8, or Latin-1 if the bytes
// are not valid UTF-8. FILE paths are resolved next to `cuePath`.
bool parseCueSheet(const QByteArray &data, const QString &cuePath, CueSheet *out, QString *error = nullptr);

bool loadCueSheetFile(const QString &cuePath, CueSheet *out, QString *error = nullptr);

// "song.flac" -> "song.cue" in the same directory, if that file exists.
QString matchingCueForAudio(const QString &audioPath);

bool isCuePath(const QString &path);
