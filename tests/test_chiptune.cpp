// test_chiptune.cpp — Unit tests for native chiptune and tracker playback
#include <QtTest/QtTest>
#include <QFile>
#include <QTemporaryDir>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../src/chiptune_player.h"
#include "../src/tag_metadata.h"

namespace {

// Build a minimal valid 4-channel ProTracker M.K. .mod file with 1 sample and 1 pattern.
QByteArray makeMinimalMod(const QByteArray &title) {
    // 20 (title) + 31*30 (samples) + 1 (songlen) + 1 (restart) + 128 (orders) + 4 ("M.K.") = 1084
    // + 1024 (1 pattern: 64 rows * 4 channels * 4 bytes) + 64 (sample 1 data)
    QByteArray data(1084 + 1024 + 64, '\0');

    // Song title (max 20 bytes)
    const int titleLen = std::min<int>(title.size(), 20);
    std::memcpy(data.data(), title.constData(), static_cast<size_t>(titleLen));

    // Sample 1 header starts at offset 20 (30 bytes):
    // 0..21: name, 22..23: length in 16-bit words (big-endian), 24: finetune, 25: volume (0..64),
    // 26..27: repeat offset (words), 28..29: repeat length (words, 1 = no loop, >1 = loop)
    const int s1 = 20;
    data[s1 + 22] = 0;
    data[s1 + 23] = 32; // 32 words = 64 bytes
    data[s1 + 24] = 0;  // finetune
    data[s1 + 25] = 64; // max volume
    data[s1 + 26] = 0;
    data[s1 + 27] = 0;  // loop start = 0
    data[s1 + 28] = 0;
    data[s1 + 29] = 32; // loop length = 32 words (continuous tone)

    // Song length = 1 pattern, restart = 127, order[0] = 0
    data[950] = 1;
    data[951] = 127;
    data[952] = 0;

    // ProTracker 4-channel signature
    std::memcpy(data.data() + 1080, "M.K.", 4);

    // Pattern 0, row 0, channel 0: trigger sample 1 at period 428 (C-2)
    // ProTracker note format:
    // byte0 = (sample & 0xF0) | ((period >> 8) & 0x0F)
    // byte1 = period & 0xFF
    // byte2 = ((sample & 0x0F) << 4) | (effect & 0x0F)
    // byte3 = effectParam
    const int p0 = 1084;
    const int period = 428;
    const int sample = 1;
    data[p0 + 0] = static_cast<char>((sample & 0xF0) | ((period >> 8) & 0x0F));
    data[p0 + 1] = static_cast<char>(period & 0xFF);
    data[p0 + 2] = static_cast<char>((sample & 0x0F) << 4);
    data[p0 + 3] = 0;

    // Sample 1 PCM data: 64-byte signed 8-bit square wave
    const int pcmOff = 1084 + 1024;
    for (int i = 0; i < 64; ++i)
        data[pcmOff + i] = static_cast<char>(i < 32 ? 96 : -96);

    return data;
}

// Build a minimal valid NESM (.nsf) file with 6502 code that plays a pulse tone on channel 1.
QByteArray makeMinimalNsf(const QByteArray &title, const QByteArray &artist) {
    // 128-byte NESM header + 6502 init/play routines at $8000 / $8020
    QByteArray data(128 + 64, '\0');
    data[0] = 'N'; data[1] = 'E'; data[2] = 'S'; data[3] = 'M'; data[4] = 0x1A;
    data[5] = 1; // version
    data[6] = 1; // total songs
    data[7] = 1; // starting song
    // Load address $8000, Init address $8000, Play address $8020 (little-endian)
    data[8] = 0x00;  data[9] = static_cast<char>(0x80);
    data[10] = 0x00; data[11] = static_cast<char>(0x80);
    data[12] = 0x20; data[13] = static_cast<char>(0x80);

    std::memcpy(data.data() + 14, title.constData(), static_cast<size_t>(std::min<int>(title.size(), 31)));
    std::memcpy(data.data() + 46, artist.constData(), static_cast<size_t>(std::min<int>(artist.size(), 31)));
    std::memcpy(data.data() + 78, "2026", 4);

    // NTSC speed = 16666 us (0x411A)
    data[110] = 0x1A; data[111] = 0x41;
    // PAL speed = 20000 us (0x4E20)
    data[120] = 0x20; data[121] = 0x4E;
    // NTSC/PAL flags: 0 = NTSC
    data[122] = 0;

    // 6502 Init routine at $8000 (offset 128):
    // LDA #$01; STA $4015 (enable Pulse 1)
    // LDA #$BF; STA $4000 (50% duty, constant volume 15)
    // LDA #$00; STA $4001 (sweep off)
    // LDA #$FE; STA $4002 (timer low)
    // LDA #$08; STA $4003 (timer high + length counter load)
    // RTS
    const unsigned char initCode[] = {
        0xA9, 0x01, 0x8D, 0x15, 0x40,
        0xA9, 0xBF, 0x8D, 0x00, 0x40,
        0xA9, 0x00, 0x8D, 0x01, 0x40,
        0xA9, 0xFE, 0x8D, 0x02, 0x40,
        0xA9, 0x08, 0x8D, 0x03, 0x40,
        0x60
    };
    std::memcpy(data.data() + 128, initCode, sizeof(initCode));

    // 6502 Play routine at $8020 (offset 128 + 32): RTS
    data[128 + 32] = 0x60;
    return data;
}

// Build a minimal valid PSID v2 (.sid) file that plays a sawtooth tone on SID voice 1 without needing C64 ROMs.
QByteArray makeMinimalSid(const QByteArray &title, const QByteArray &author, const QByteArray &released) {
    // PSID v2 header = 124 bytes (0x7C) + 6502 code at $1000
    QByteArray data(124 + 64, '\0');
    std::memcpy(data.data(), "PSID", 4);
    // Version = 2 (big-endian)
    data[4] = 0x00; data[5] = 0x02;
    // Data offset = 0x007C
    data[6] = 0x00; data[7] = 0x7C;
    // Load address = 0x1000, Init = 0x1000, Play = 0x1030
    data[8] = 0x10;  data[9] = 0x00;
    data[10] = 0x10; data[11] = 0x00;
    data[12] = 0x10; data[13] = 0x30;
    // Songs = 1, Start song = 1
    data[14] = 0x00; data[15] = 0x01;
    data[16] = 0x00; data[17] = 0x01;
    // Speed = 0 (VBI)
    // Title (0x16, 32 bytes), Author (0x36, 32 bytes), Released (0x56, 32 bytes)
    std::memcpy(data.data() + 0x16, title.constData(), static_cast<size_t>(std::min<int>(title.size(), 31)));
    std::memcpy(data.data() + 0x36, author.constData(), static_cast<size_t>(std::min<int>(author.size(), 31)));
    std::memcpy(data.data() + 0x56, released.constData(), static_cast<size_t>(std::min<int>(released.size(), 31)));
    // Flags at 0x76: PAL + 6581
    data[0x76] = 0x00; data[0x77] = 0x14;

    // 6502 Init at $1000 (offset 124):
    // LDA #$0F; STA $D418 (master volume 15)
    // LDA #$00; STA $D400 (voice 1 freq low)
    // LDA #$1C; STA $D401 (voice 1 freq high)
    // LDA #$00; STA $D405 (attack=0, decay=0)
    // LDA #$F0; STA $D406 (sustain=15, release=0)
    // LDA #$21; STA $D404 (sawtooth + gate on)
    // RTS
    const unsigned char initCode[] = {
        0xA9, 0x0F, 0x8D, 0x18, 0xD4,
        0xA9, 0x00, 0x8D, 0x00, 0xD4,
        0xA9, 0x1C, 0x8D, 0x01, 0xD4,
        0xA9, 0x00, 0x8D, 0x05, 0xD4,
        0xA9, 0xF0, 0x8D, 0x06, 0xD4,
        0xA9, 0x21, 0x8D, 0x04, 0xD4,
        0x60
    };
    std::memcpy(data.data() + 124, initCode, sizeof(initCode));

    // 6502 Play at $1030 (offset 124 + 48): RTS
    data[124 + 48] = 0x60;
    return data;
}

float peakAmplitude(const std::vector<float> &pcm, int frames) {
    float peak = 0.0f;
    const int n = frames * Chiptune::kChannels;
    for (int i = 0; i < n; ++i)
        peak = std::max(peak, std::fabs(pcm[static_cast<size_t>(i)]));
    return peak;
}

bool writeBytes(const QString &path, const QByteArray &bytes) {
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    return f.write(bytes) == bytes.size();
}

} // namespace

class ChiptuneTest : public QObject {
    Q_OBJECT

private slots:
    void testExtensionDetection() {
        QVERIFY(!Chiptune::isChiptuneFile(QString()));
        QVERIFY(!Chiptune::isChiptuneFile(QStringLiteral("/tmp/song.mp3")));
        QVERIFY(!Chiptune::isChiptuneFile(QStringLiteral("/tmp/song.flac")));
        QVERIFY(!Chiptune::isChiptuneFile(QStringLiteral("/tmp/readme.txt")));

        if (Chiptune::hasOpenMptSupport()) {
            const QStringList trackerExts = {
                "mod", "xm", "s3m", "it", "mptm", "stm", "mtm", "669", "med", "okt",
                "far", "ult", "amf", "dmf", "dsm", "mt2", "psm", "ptm", "umx", "mo3"
            };
            for (const QString &ext : trackerExts) {
                const QString lower = QStringLiteral("/music/track.") + ext;
                const QString upper = QStringLiteral("/music/TRACK.") + ext.toUpper();
                QCOMPARE(Chiptune::backendForPath(lower), Chiptune::Backend::OpenMpt);
                QCOMPARE(Chiptune::backendForPath(upper), Chiptune::Backend::OpenMpt);
                QVERIFY(Chiptune::isChiptuneFile(lower));
            }
        }

        if (Chiptune::hasGmeSupport()) {
            const QStringList gmeExts = {
                "nsf", "nsfe", "spc", "gbs", "vgm", "vgz", "hes", "gym", "ay", "kss", "sap"
            };
            for (const QString &ext : gmeExts) {
                const QString lower = QStringLiteral("/music/chip.") + ext;
                const QString upper = QStringLiteral("/music/CHIP.") + ext.toUpper();
                QCOMPARE(Chiptune::backendForPath(lower), Chiptune::Backend::Gme);
                QCOMPARE(Chiptune::backendForPath(upper), Chiptune::Backend::Gme);
                QVERIFY(Chiptune::isChiptuneFile(lower));
            }
        }

        if (Chiptune::hasSidSupport()) {
            const QStringList sidExts = {"sid", "psid", "rsid"};
            for (const QString &ext : sidExts) {
                const QString lower = QStringLiteral("/music/c64.") + ext;
                const QString upper = QStringLiteral("/music/C64.") + ext.toUpper();
                QCOMPARE(Chiptune::backendForPath(lower), Chiptune::Backend::Sid);
                QCOMPARE(Chiptune::backendForPath(upper), Chiptune::Backend::Sid);
                QVERIFY(Chiptune::isChiptuneFile(lower));
            }
        }

        if (Chiptune::hasAnySupport()) {
            QVERIFY(!Chiptune::supportedExtensions().isEmpty());
            QVERIFY(!Chiptune::supportedGlobFilters().isEmpty());
            QVERIFY(!Chiptune::fileDialogFilterPatterns().isEmpty());
            QVERIFY(!Chiptune::supportedMimeTypes().isEmpty());
        }
    }

    void testOpenMptDecodeAndSeek() {
        if (!Chiptune::hasOpenMptSupport())
            QSKIP("libopenmpt not enabled in this build");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("test_song.mod"));
        QVERIFY(writeBytes(path, makeMinimalMod("TestTracker")));

        const Chiptune::Metadata meta = Chiptune::probeMetadata(path);
        QVERIFY(meta.valid);
        QCOMPARE(meta.backend, Chiptune::Backend::OpenMpt);
        QCOMPARE(meta.title, QStringLiteral("TestTracker"));
        QVERIFY(meta.durationMs > 0);

        // Verify TagMetadata integration
        const MediaTags tags = TagMetadata::readTags(path);
        QVERIFY(tags.valid);
        QCOMPARE(tags.title, QStringLiteral("TestTracker"));
        QCOMPARE(TagMetadata::displayTitle(path), QStringLiteral("TestTracker"));
        QVERIFY(TagMetadata::mediaLengthMs(path) > 0);
        const MediaAudioInfo ainfo = TagMetadata::readAudioInfo(path);
        QVERIFY(ainfo.valid);
        QCOMPARE(ainfo.sampleRate, Chiptune::kSampleRate);
        QCOMPARE(ainfo.channels, Chiptune::kChannels);

        // Tag writing must cleanly refuse chiptunes
        QString writeErr;
        QVERIFY(!TagMetadata::writeTags(path, tags, &writeErr));
        QVERIFY(!writeErr.isEmpty());

        // Decode PCM, seek, and close
        Chiptune::Decoder dec;
        QString err;
        QVERIFY2(dec.open(path, &err), qPrintable(err));
        QVERIFY(dec.isOpen());
        QVERIFY(dec.durationMs() > 0);

        std::vector<float> buf(4096 * Chiptune::kChannels, 0.0f);
        const int frames = dec.readFrames(buf.data(), 4096);
        QVERIFY(frames > 0);
        QVERIFY(dec.positionMs() > 0);
        QVERIFY(peakAmplitude(buf, frames) > 0.01f);

        const qint64 midMs = dec.durationMs() / 2;
        QVERIFY(dec.seekMs(midMs));
        QVERIFY(std::abs(dec.positionMs() - midMs) < 500);
        QVERIFY(dec.seekMs(0));
        QCOMPARE(dec.positionMs(), qint64(0));

        dec.close();
        QVERIFY(!dec.isOpen());
    }

    void testGmeDecodeSeekAndFadeEof() {
        if (!Chiptune::hasGmeSupport())
            QSKIP("libgme not enabled in this build");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("test_nes.nsf"));
        QVERIFY(writeBytes(path, makeMinimalNsf("TestNES", "TestChip")));

        const Chiptune::Metadata meta = Chiptune::probeMetadata(path);
        QVERIFY(meta.valid);
        QCOMPARE(meta.backend, Chiptune::Backend::Gme);
        QCOMPARE(meta.title, QStringLiteral("TestNES"));
        QCOMPARE(meta.artist, QStringLiteral("TestChip"));
        QVERIFY(meta.durationMs > 0);

        QCOMPARE(TagMetadata::displayTitle(path), QStringLiteral("TestChip - TestNES"));
        QVERIFY(TagMetadata::mediaLengthMs(path) > 0);

        Chiptune::Decoder dec;
        dec.setLoopDurationMs(200, 50);
        QString err;
        QVERIFY2(dec.open(path, &err), qPrintable(err));
        QCOMPARE(dec.durationMs(), qint64(200));

        std::vector<float> buf(2048 * Chiptune::kChannels, 0.0f);
        const int frames = dec.readFrames(buf.data(), 2048);
        QVERIFY(frames > 0);
        QVERIFY(peakAmplitude(buf, frames) > 0.005f);

        QVERIFY(dec.seekMs(100));
        QCOMPARE(dec.positionMs(), qint64(100));

        // Render to EOF and verify clean termination
        int totalTail = 0;
        for (int iter = 0; iter < 32; ++iter) {
            const int n = dec.readFrames(buf.data(), 1024);
            if (n == 0)
                break;
            totalTail += n;
        }
        QVERIFY(totalTail > 0);
        QCOMPARE(dec.readFrames(buf.data(), 1024), 0);

        dec.close();
        QVERIFY(!dec.isOpen());
    }

    void testSidDecodeRomFreeSeekAndFadeEof() {
        if (!Chiptune::hasSidSupport())
            QSKIP("libsidplayfp not enabled in this build");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("test_c64.sid"));
        QVERIFY(writeBytes(path, makeMinimalSid("TestSID", "TestAuthor", "2026")));

        const Chiptune::Metadata meta = Chiptune::probeMetadata(path);
        QVERIFY(meta.valid);
        QCOMPARE(meta.backend, Chiptune::Backend::Sid);
        QCOMPARE(meta.title, QStringLiteral("TestSID"));
        QCOMPARE(meta.artist, QStringLiteral("TestAuthor"));
        QCOMPARE(meta.album, QStringLiteral("2026"));
        QCOMPARE(meta.durationMs, Chiptune::kDefaultDurationMs);

        QCOMPARE(TagMetadata::displayTitle(path), QStringLiteral("TestAuthor - TestSID"));

        Chiptune::Decoder dec;
        dec.setLoopDurationMs(200, 50);
        QString err;
        QVERIFY2(dec.open(path, &err), qPrintable(err));
        QCOMPARE(dec.durationMs(), qint64(200));

        std::vector<float> buf(2048 * Chiptune::kChannels, 0.0f);
        float maxPeak = 0.0f;
        for (int i = 0; i < 3; ++i) {
            const int frames = dec.readFrames(buf.data(), 2048);
            QVERIFY(frames > 0);
            maxPeak = std::max(maxPeak, peakAmplitude(buf, frames));
        }
        QVERIFY(maxPeak > 0.005f);

        // Seek backwards to 0 and forwards to 120ms
        QVERIFY(dec.seekMs(0));
        QCOMPARE(dec.positionMs(), qint64(0));
        QVERIFY(dec.seekMs(120));
        QVERIFY(std::abs(dec.positionMs() - 120) < 25);

        // Drain to EOF
        int totalTail = 0;
        for (int iter = 0; iter < 32; ++iter) {
            const int n = dec.readFrames(buf.data(), 1024);
            if (n == 0)
                break;
            totalTail += n;
        }
        QVERIFY(totalTail > 0);
        QCOMPARE(dec.readFrames(buf.data(), 1024), 0);

        dec.close();
        QVERIFY(!dec.isOpen());
    }

    void testInvalidFilesHandledCleanly() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        Chiptune::Decoder dec;
        QString err;
        QVERIFY(!dec.open(dir.filePath(QStringLiteral("missing.mod")), &err));
        QVERIFY(!err.isEmpty());

        if (Chiptune::hasOpenMptSupport()) {
            const QString badMod = dir.filePath(QStringLiteral("corrupt.mod"));
            QVERIFY(writeBytes(badMod, QByteArray("not a valid module")));
            QVERIFY(!dec.open(badMod, &err));
            QVERIFY(!Chiptune::probeMetadata(badMod).valid);
        }
        if (Chiptune::hasGmeSupport()) {
            const QString badNsf = dir.filePath(QStringLiteral("corrupt.nsf"));
            QVERIFY(writeBytes(badNsf, QByteArray("not a valid nsf")));
            QVERIFY(!dec.open(badNsf, &err));
            QVERIFY(!Chiptune::probeMetadata(badNsf).valid);
        }
        if (Chiptune::hasSidSupport()) {
            const QString badSid = dir.filePath(QStringLiteral("corrupt.sid"));
            QVERIFY(writeBytes(badSid, QByteArray("not a valid sid")));
            QVERIFY(!dec.open(badSid, &err));
            QVERIFY(!Chiptune::probeMetadata(badSid).valid);
        }
    }
};

QTEST_MAIN(ChiptuneTest)
#include "test_chiptune.moc"

