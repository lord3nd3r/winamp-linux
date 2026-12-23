#include <QtTest>
#include <QObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QSettings>
#include <cstring>
#include <zlib.h>
#include "../src/playlist.h"
#include "../src/modern_skin.h"
#include "../src/equalizer.h"
#include "../src/cue_sheet.h"
#include "../src/disc.h"

static void appendU16(QByteArray *b, quint16 v) {
    b->append(char(v & 0xff));
    b->append(char((v >> 8) & 0xff));
}
static void appendU32(QByteArray *b, quint32 v) {
    appendU16(b, quint16(v & 0xffff));
    appendU16(b, quint16(v >> 16));
}

struct StoredZipItem {
    QString name;
    QByteArray data;
    quint32 declaredUncomp = 0; // 0 means "use data.size()"
    bool deflate = false;
};

static QByteArray deflateRaw(const QByteArray &in) {
    z_stream strm;
    std::memset(&strm, 0, sizeof(strm));
    deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    QByteArray out(in.size() + 64, Qt::Uninitialized);
    strm.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(in.constData()));
    strm.avail_in = static_cast<uInt>(in.size());
    strm.next_out = reinterpret_cast<Bytef *>(out.data());
    strm.avail_out = static_cast<uInt>(out.size());
    deflate(&strm, Z_FINISH);
    out.resize(static_cast<int>(strm.total_out));
    deflateEnd(&strm);
    return out;
}

static QByteArray makeZip(const QList<StoredZipItem> &items) {
    QByteArray local;
    QByteArray central;
    for (const StoredZipItem &item : items) {
        const QByteArray name = item.name.toUtf8();
        const QByteArray payload = item.deflate ? deflateRaw(item.data) : item.data;
        const quint32 crc = crc32(0L, reinterpret_cast<const Bytef *>(item.data.constData()),
                                   static_cast<uInt>(item.data.size()));
        const quint32 uncomp = item.declaredUncomp ? item.declaredUncomp : quint32(item.data.size());
        const quint16 method = item.deflate ? 8 : 0;
        const quint32 offset = quint32(local.size());
        auto writeHeader = [&](QByteArray *dst, bool centralHeader) {
            dst->append(centralHeader ? QByteArray("PK\x01\x02", 4) : QByteArray("PK\x03\x04", 4));
            appendU16(dst, 20);
            if (centralHeader)
                appendU16(dst, 20);
            appendU16(dst, 0);
            appendU16(dst, method);
            appendU16(dst, 0);
            appendU16(dst, 0);
            appendU32(dst, crc);
            appendU32(dst, quint32(payload.size()));
            appendU32(dst, uncomp);
            appendU16(dst, quint16(name.size()));
            appendU16(dst, 0);
            if (centralHeader) {
                appendU16(dst, 0);
                appendU16(dst, 0);
                appendU16(dst, 0);
                appendU32(dst, 0);
                appendU32(dst, offset);
            }
            dst->append(name);
        };
        writeHeader(&local, false);
        local.append(payload);
        writeHeader(&central, true);
    }
    const quint32 cdOff = quint32(local.size());
    QByteArray zip = local + central;
    zip.append("PK\x05\x06", 4);
    appendU16(&zip, 0);
    appendU16(&zip, 0);
    appendU16(&zip, quint16(items.size()));
    appendU16(&zip, quint16(items.size()));
    appendU32(&zip, quint32(central.size()));
    appendU32(&zip, cdOff);
    appendU16(&zip, 0);
    return zip;
}

// Mock/stub any global required variables if not linked
// In our build, playlist.cpp links with constants.h which declares the externs.
// We should define them here so the test executable links properly if main.cpp is not linked.
bool g_isModernSkin = false;
class ModernSkinEngine;
ModernSkinEngine *g_modernSkin = nullptr;
SkinPlaylistColors g_plColors;
bool g_snapWindowsEnabled = true;
int g_snapDistance = 25;

class TestPlaylist : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    
    void testAddAndClear();
    void testNavigation();
    void testSortingAndReversal();
    void testSelectionAndRemoval();
    void testRemoveDeadFiles();
    void testAddFolderAsync();
    void testPreferenceSettingsPersist();
    void testRecycleBinRestore();
    void testCueEdits();
    void testPlaylistTransactions();
    void testStandaloneSkin();
    void testClearDuringScan();
    void testRestoreAfterProbe();
    void testDragReorder();
    void testEqualizerOffWithoutAudioTap();
    void testFolderScanDestructorWaits();
    void testPlaylistEntries();
    void testOpenPlaylistText();
    void testDurationProbeOneAtATime();
    void testSkinResolveAndBitmapFont();
    void testSkinArchiveNestedAndRefresh();
    void testCueParserAndBoundaries();
    void testDiscTocMapping();

private:
    void assertRowsMatchTracks(PlaylistWindow &playlist) const;
};

void TestPlaylist::initTestCase() {
    // Set up app name for translation/settings
    QCoreApplication::setApplicationName("WinampTest");
}

void TestPlaylist::cleanupTestCase() {
}

void TestPlaylist::testAddAndClear() {
    PlaylistWindow playlist;
    QCOMPARE(playlist.trackCount(), 0);
    
    // Add remote track (bypasses file check)
    playlist.addTrack("http://example.com/track1.mp3");
    QCOMPARE(playlist.trackCount(), 1);
    QCOMPARE(playlist.trackAt(0), QString("http://example.com/track1.mp3"));
    
    // Add invalid local file (should be ignored)
    playlist.addTrack("/nonexistent/file/path/here.mp3");
    QCOMPARE(playlist.trackCount(), 1);
    
    // Clear playlist
    playlist.clearPlaylist();
    QCOMPARE(playlist.trackCount(), 0);
}

void TestPlaylist::testNavigation() {
    PlaylistWindow playlist;
    
    // Add some mock remote tracks
    playlist.addTrack("http://example.com/a.mp3");
    playlist.addTrack("http://example.com/b.mp3");
    playlist.addTrack("http://example.com/c.mp3");
    
    QCOMPARE(playlist.trackCount(), 3);
    QCOMPARE(playlist.currentTrackIndex(), -1); // No selection initially
    
    playlist.setCurrentTrackIndex(1);
    QCOMPARE(playlist.currentTrackIndex(), 1);
    QCOMPARE(playlist.trackAt(playlist.currentTrackIndex()), QString("http://example.com/b.mp3"));
    
    // Test next/prev nav
    playlist.nextTrack();
    QCOMPARE(playlist.currentTrackIndex(), 2);
    
    playlist.prevTrack();
    QCOMPARE(playlist.currentTrackIndex(), 1);
    
    playlist.prevTrack();
    QCOMPARE(playlist.currentTrackIndex(), 0);
}

void TestPlaylist::testSortingAndReversal() {
    PlaylistWindow playlist;
    
    // Add remote tracks in unsorted order
    playlist.addTrack("http://example.com/z.mp3");
    playlist.addTrack("http://example.com/m.mp3");
    playlist.addTrack("http://example.com/a.mp3");
    
    QCOMPARE(playlist.trackCount(), 3);
    QCOMPARE(playlist.trackAt(0), QString("http://example.com/z.mp3"));
    QCOMPARE(playlist.trackAt(1), QString("http://example.com/m.mp3"));
    QCOMPARE(playlist.trackAt(2), QString("http://example.com/a.mp3"));
    
    // Test reverse list
    playlist.reverseList();
    QCOMPARE(playlist.trackAt(0), QString("http://example.com/a.mp3"));
    QCOMPARE(playlist.trackAt(1), QString("http://example.com/m.mp3"));
    QCOMPARE(playlist.trackAt(2), QString("http://example.com/z.mp3"));
    
    // Test sort by filename/title
    playlist.sortByFilename();
    QCOMPARE(playlist.trackAt(0), QString("http://example.com/a.mp3"));
    QCOMPARE(playlist.trackAt(1), QString("http://example.com/m.mp3"));
    QCOMPARE(playlist.trackAt(2), QString("http://example.com/z.mp3"));
    
    // Sort reverse and sort again
    playlist.reverseList();
    playlist.sortByPath();
    QCOMPARE(playlist.trackAt(0), QString("http://example.com/a.mp3"));
    
    // Test randomize list doesn't lose items
    playlist.randomizeList();
    QCOMPARE(playlist.trackCount(), 3);
    QStringList all = playlist.allTracks();
    QVERIFY(all.contains("http://example.com/a.mp3"));
    QVERIFY(all.contains("http://example.com/m.mp3"));
    QVERIFY(all.contains("http://example.com/z.mp3"));
}

void TestPlaylist::testSelectionAndRemoval() {
    PlaylistWindow playlist;
    playlist.addTrack("http://example.com/1.mp3");
    playlist.addTrack("http://example.com/2.mp3");
    playlist.addTrack("http://example.com/3.mp3");
    
    // Select index 1 (2.mp3)
    playlist.listWidget->item(1)->setSelected(true);
    
    // Remove selected
    playlist.removeSelected();
    QCOMPARE(playlist.trackCount(), 2);
    QCOMPARE(playlist.trackAt(0), QString("http://example.com/1.mp3"));
    QCOMPARE(playlist.trackAt(1), QString("http://example.com/3.mp3"));
    
    // Reset and test cropSelected
    playlist.clearPlaylist();
    playlist.addTrack("http://example.com/1.mp3");
    playlist.addTrack("http://example.com/2.mp3");
    playlist.addTrack("http://example.com/3.mp3");
    
    playlist.listWidget->item(1)->setSelected(true);
    playlist.cropSelected();
    QCOMPARE(playlist.trackCount(), 1);
    QCOMPARE(playlist.trackAt(0), QString("http://example.com/2.mp3"));
}

void TestPlaylist::testRemoveDeadFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    
    QString existingFile = dir.filePath("test_exist.mp3");
    QFile file(existingFile);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("mock media content");
    file.close();
    
    QString missingFile = dir.filePath("test_missing.mp3");
    
    PlaylistWindow playlist;
    // Inject both paths without addTrack: addTrack queues a QMediaPlayer duration
    // probe that can SIGSEGV in headless CI when GStreamer lacks a full graph.
    // removeDeadFiles() only checks QFile::exists / remote URLs.
    playlist.tracks.append(existingFile);
    playlist.tracks.append(missingFile);
    playlist.trackDurations.append(0);
    playlist.trackDurations.append(0);
    playlist.rebuildListDisplay();
    QCOMPARE(playlist.trackCount(), 2);
    
    playlist.removeDeadFiles();
    QCOMPARE(playlist.trackCount(), 1);
    QCOMPARE(playlist.trackAt(0), existingFile);
}

void TestPlaylist::testAddFolderAsync() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    
    // Create nested directory structure
    QString subDirPath = dir.filePath("subdir");
    QDir().mkpath(subDirPath);
    
    // Create a few files in root and subdir
    QString file1 = dir.filePath("track1.mp3");
    QFile f1(file1);
    QVERIFY(f1.open(QIODevice::WriteOnly));
    f1.write("dummy");
    f1.close();
    
    QString file2 = subDirPath + "/track2.flac";
    QFile f2(file2);
    QVERIFY(f2.open(QIODevice::WriteOnly));
    f2.write("dummy");
    f2.close();
    
    // Create a non-audio file (should be ignored)
    QString file3 = dir.filePath("readme.txt");
    QFile f3(file3);
    QVERIFY(f3.open(QIODevice::WriteOnly));
    f3.write("dummy");
    f3.close();
    
    PlaylistWindow playlist;
    QCOMPARE(playlist.trackCount(), 0);
    
    // Run async directory load
    playlist.addFolderAsync(dir.path(), false);
    
    // Wait for the background thread to finish and trigger the posted callback
    QTest::qWait(1000);
    
    // Check that files are added and readme.txt is ignored
    QCOMPARE(playlist.trackCount(), 2);
    
    QStringList expected;
    expected << QFileInfo(file1).absoluteFilePath() << QFileInfo(file2).absoluteFilePath();
    expected.sort();
    
    QCOMPARE(playlist.trackAt(0), expected[0]);
    QCOMPARE(playlist.trackAt(1), expected[1]);
}

// Regression test for the Preferences dialog controls that used to be cosmetic-only
// (see PreferencesDialog / WinampWindow::applyPreferenceChange): confirms values actually
// round-trip through PlaylistWindow::saveSettings()/loadSettings().
void TestPlaylist::testPreferenceSettingsPersist() {
    QTemporaryDir dir;
    QString cfgPath = dir.path() + "/prefs.conf";

    {
        PlaylistWindow p1;
        p1.setUseCustomFont(true);
        p1.setPlaylistFontFamily("Tahoma");
        p1.setPlaylistFontSizeOnly(14);
        p1.setRecycleBinEnabled(true);
        p1.setShowTrackNumbers(false);

        QSettings s(cfgPath, QSettings::IniFormat);
        p1.saveSettings(s);
        s.sync();
    }

    PlaylistWindow p2;
    QCOMPARE(p2.customFontEnabled(), false); // sanity: defaults before load
    QSettings s2(cfgPath, QSettings::IniFormat);
    p2.loadSettings(s2);

    QCOMPARE(p2.customFontEnabled(), true);
    QCOMPARE(p2.fontFamily(), QString("Tahoma"));
    QCOMPARE(p2.fontSize(), 14);
    QCOMPARE(p2.recycleBinEnabled(), true);
    QCOMPARE(p2.trackNumbersShown(), false);

    // trackDisplayName should drop the "N. " prefix when showTrackNumbers is off
    QCOMPARE(p2.trackDisplayName(0, "song.mp3"), QString("song.mp3"));
    p2.setShowTrackNumbers(true);
    QCOMPARE(p2.trackDisplayName(0, "song.mp3"), QString("1. song.mp3"));
}

void TestPlaylist::assertRowsMatchTracks(PlaylistWindow &playlist) const {
    QCOMPARE(playlist.listWidget->count(), playlist.trackCount());
    QCOMPARE(playlist.trackDurations.size(), playlist.trackCount());
    QStringList seen;
    for (int i = 0; i < playlist.trackCount(); ++i) {
        const QString path = playlist.listWidget->item(i)->data(Qt::UserRole).toString();
        QCOMPARE(path, playlist.trackAt(i));
        QVERIFY(!seen.contains(path));
        seen.append(path);
        QCOMPARE(playlist.listWidget->item(i)->text(), playlist.trackDisplayName(i, path));
    }
}

void TestPlaylist::testDragReorder() {
    PlaylistWindow playlist;
    playlist.addTrack("http://example.com/a.mp3");
    playlist.addTrack("http://example.com/b.mp3");
    playlist.addTrack("http://example.com/c.mp3");
    playlist.addTrack("http://example.com/d.mp3");
    playlist.trackDurations = {10, 20, 30, 40};
    assertRowsMatchTracks(playlist);

    const QString a = QStringLiteral("http://example.com/a.mp3");
    const QString b = QStringLiteral("http://example.com/b.mp3");
    const QString c = QStringLiteral("http://example.com/c.mp3");
    const QString d = QStringLiteral("http://example.com/d.mp3");

    // Move the first row to the end. The old rowsMoved handler passed
    // destination == size() to QList::move and aborted.
    playlist.moveTrackRows({0}, playlist.trackCount());
    QCOMPARE(playlist.allTracks(), QStringList({b, c, d, a}));
    QCOMPARE(playlist.trackDurations, (QList<qint64>{20, 30, 40, 10}));
    QCOMPARE(playlist.listWidget->count(), 4);
    assertRowsMatchTracks(playlist);

    // Last row to the start.
    playlist.moveTrackRows({3}, 0);
    QCOMPARE(playlist.allTracks(), QStringList({a, b, c, d}));
    QCOMPARE(playlist.trackDurations, (QList<qint64>{10, 20, 30, 40}));
    assertRowsMatchTracks(playlist);

    // Two rows to the end, then a non-contiguous gather.
    playlist.moveTrackRows({0, 1}, playlist.trackCount());
    QCOMPARE(playlist.allTracks(), QStringList({c, d, a, b}));
    QCOMPARE(playlist.trackDurations, (QList<qint64>{30, 40, 10, 20}));
    playlist.moveTrackRows({0, 2}, playlist.trackCount());
    QCOMPARE(playlist.allTracks(), QStringList({d, b, c, a}));
    QCOMPARE(playlist.trackDurations, (QList<qint64>{40, 20, 30, 10}));
    assertRowsMatchTracks(playlist);

    // Dropping a row onto itself or just after itself keeps the list.
    const QStringList unchanged = playlist.allTracks();
    playlist.moveTrackRows({1}, 1);
    playlist.moveTrackRows({1}, 2);
    playlist.moveTrackRows({0, 1}, 0);
    playlist.moveTrackRows({0, 1}, 2);
    QCOMPARE(playlist.allTracks(), unchanged);
    QCOMPARE(playlist.listWidget->count(), unchanged.size());

    // Same moves through the model. destination == count is the append that aborted.
    QVERIFY(playlist.listWidget->model()->moveRows(
        QModelIndex(), 0, 1, QModelIndex(), playlist.trackCount()));
    QCOMPARE(playlist.allTracks(), QStringList({b, c, a, d}));
    QCOMPARE(playlist.trackDurations, (QList<qint64>{20, 30, 10, 40}));
    assertRowsMatchTracks(playlist);

    QVERIFY(playlist.listWidget->model()->moveRows(
        QModelIndex(), 0, 2, QModelIndex(), playlist.trackCount()));
    QCOMPARE(playlist.allTracks(), QStringList({a, d, b, c}));
    QCOMPARE(playlist.trackDurations, (QList<qint64>{10, 40, 20, 30}));
    assertRowsMatchTracks(playlist);

    QVERIFY(playlist.listWidget->model()->moveRows(
        QModelIndex(), 3, 1, QModelIndex(), 0));
    QCOMPARE(playlist.allTracks(), QStringList({c, a, d, b}));
    QCOMPARE(playlist.trackDurations, (QList<qint64>{30, 10, 40, 20}));
    assertRowsMatchTracks(playlist);

    // A destination inside the source block is rejected and must not abort or reshuffle.
    const QStringList blocked = playlist.allTracks();
    QVERIFY(!playlist.listWidget->model()->moveRows(
        QModelIndex(), 0, 1, QModelIndex(), 0));
    QVERIFY(!playlist.listWidget->model()->moveRows(
        QModelIndex(), 0, 1, QModelIndex(), 1));
    QVERIFY(!playlist.listWidget->model()->moveRows(
        QModelIndex(), 0, 2, QModelIndex(), 1));
    QVERIFY(!playlist.listWidget->model()->moveRows(
        QModelIndex(), 0, 2, QModelIndex(), 2));
    QCOMPARE(playlist.allTracks(), blocked);
    assertRowsMatchTracks(playlist);

    // Double-click plays the file shown on that row.
    QSignalSpy spy(&playlist, &PlaylistWindow::trackDoubleClicked);
    QListWidgetItem *shown = playlist.listWidget->item(playlist.listWidget->count() - 1);
    QVERIFY(shown);
    emit playlist.listWidget->itemDoubleClicked(shown);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toString(), shown->data(Qt::UserRole).toString());
    QCOMPARE(spy.at(0).at(0).toString(), playlist.trackAt(playlist.trackCount() - 1));

    // A row past tracks[] must still play its own path instead of indexing off the end.
    auto *extra = new QListWidgetItem(QStringLiteral("ghost"));
    extra->setData(Qt::UserRole, QStringLiteral("http://example.com/ghost.mp3"));
    playlist.listWidget->addItem(extra);
    QVERIFY(playlist.listWidget->count() > playlist.trackCount());
    emit playlist.listWidget->itemDoubleClicked(extra);
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toString(), QStringLiteral("http://example.com/ghost.mp3"));

    extra->setData(Qt::UserRole, QString());
    emit playlist.listWidget->itemDoubleClicked(extra);
    QCOMPARE(spy.count(), 2);
}

void TestPlaylist::testRecycleBinRestore() {
    PlaylistWindow playlist;
    playlist.setRecycleBinEnabled(true);
    playlist.addTrack("http://example.com/a.mp3");
    playlist.addTrack("http://example.com/b.mp3");
    playlist.addTrack("http://example.com/c.mp3");
    QCOMPARE(playlist.trackCount(), 3);

    playlist.listWidget->item(1)->setSelected(true);
    playlist.removeSelected();
    QCOMPARE(playlist.trackCount(), 2);

    playlist.restoreLastRemoved();
    QCOMPARE(playlist.trackCount(), 3);
    QCOMPARE(playlist.trackAt(1), QString("http://example.com/b.mp3"));
}

void TestPlaylist::testEqualizerOffWithoutAudioTap() {
#if QT_VERSION < QT_VERSION_CHECK(6, 8, 0)
    EqualizerWindow eq;
    QVERIFY(!eq.isEnabled());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString ini = dir.filePath("eq.ini");
    {
        QSettings saved(ini, QSettings::IniFormat);
        saved.beginGroup("Equalizer");
        saved.setValue("enabled", true);
        saved.endGroup();
    }
    QSettings loaded(ini, QSettings::IniFormat);
    eq.loadSettings(loaded);
    QVERIFY(!eq.isEnabled());
#else
    QSKIP("QAudioBufferOutput is available, so the equalizer may be enabled");
#endif
}

void TestPlaylist::testFolderScanDestructorWaits() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QFile file(dir.filePath("song.mp3"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("not really audio");
    file.close();

    {
        PlaylistWindow playlist;
        playlist.addFolderAsync(dir.path(), false);
    }

    PlaylistWindow playlist;
    playlist.addFolderAsync(dir.path(), false);
    QTRY_COMPARE_WITH_TIMEOUT(playlist.trackCount(), 1, 5000);
    QCOMPARE(playlist.trackAt(0), dir.filePath("song.mp3"));
}

void TestPlaylist::testPlaylistEntries() {
    const QByteArray pls =
        "[playlist]\n"
        "NumberOfEntries=3\n"
        "File2=b.mp3\n"
        "Title1=Not a file\n"
        "File1=http://example.com/a.mp3\n"
        "Length1=-1\n"
        "File3=sub\\c.mp3\n";
    const QUrl remoteBase(QStringLiteral("http://radio.example/stations/list.pls"));
    const QStringList remote = playlistEntries(pls, remoteBase);
    QCOMPARE(remote.size(), 3);
    QCOMPARE(remote.at(0), QStringLiteral("http://example.com/a.mp3"));
    QCOMPARE(remote.at(1), QStringLiteral("http://radio.example/stations/b.mp3"));
    QCOMPARE(remote.at(2), QStringLiteral("http://radio.example/stations/sub/c.mp3"));

    const QByteArray m3u =
        "#EXTM3U\n"
        "#EXTINF:1,Skip me\n"
        "rel.mp3\n"
        "http://example.com/abs.mp3\n";
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QUrl localBase = QUrl::fromLocalFile(dir.path() + QLatin1Char('/'));
    const QStringList local = playlistEntries(m3u, localBase);
    QCOMPARE(local.size(), 2);
    QCOMPARE(local.at(0), QDir(dir.path()).absoluteFilePath(QStringLiteral("rel.mp3")));
    QCOMPARE(local.at(1), QStringLiteral("http://example.com/abs.mp3"));
}

void TestPlaylist::testOpenPlaylistText() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QDir(dir.path()).mkpath(QStringLiteral("sub"));
    QFile local(dir.filePath(QStringLiteral("b.mp3")));
    QVERIFY(local.open(QIODevice::WriteOnly));
    local.write("x");
    local.close();
    QFile nested(dir.filePath(QStringLiteral("sub/c.mp3")));
    QVERIFY(nested.open(QIODevice::WriteOnly));
    nested.write("y");
    nested.close();

    const QByteArray pls =
        "[playlist]\n"
        "File1=http://example.com/a.mp3\n"
        "Title1=Nope\n"
        "File2=b.mp3\n"
        "File3=sub/c.mp3\n"
        "NumberOfEntries=3\n";
    PlaylistWindow playlist;
    const QUrl base = QUrl::fromLocalFile(dir.path() + QLatin1Char('/'));
    QCOMPARE(playlist.addPlaylistText(pls, base), 3);
    QCOMPARE(playlist.trackCount(), 3);
    QCOMPARE(playlist.trackAt(0), QStringLiteral("http://example.com/a.mp3"));
    QCOMPARE(playlist.trackAt(1), local.fileName());
    QCOMPARE(playlist.trackAt(2), nested.fileName());
}

static QString makeTinyMp3(const QString &path) {
    // MPEG-1 Layer III, 32 kbps, 44.1 kHz, mono — frame size is 104 bytes.
    // ~100 frames (~2.6s) so TagLib Fast reports a non-zero length.
    QByteArray frame(104, '\0');
    frame[0] = char(0xFF);
    frame[1] = char(0xFB);
    frame[2] = char(0x10);
    frame[3] = char(0xC4);
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return QString();
    for (int i = 0; i < 100; ++i)
        f.write(frame);
    f.close();
    return path;
}

void TestPlaylist::testStandaloneSkin() {
    QTemporaryDir dir;
    QPixmap tile(16, 24);
    tile.fill(Qt::red);
    QVERIFY(tile.save(dir.filePath("tile.png")));
    QFile xml(dir.filePath("skin.xml"));
    QVERIFY(xml.open(QIODevice::WriteOnly));
    xml.write("<WinampAbstractionLayer><elements>");
    for (const auto *id : {"top.left", "top.tile", "top.right", "titlebar.middle",
                           "left", "middle", "right", "bottom.left", "bottom.middle",
                           "bottom.right", "button.close"}) {
        xml.write(QByteArray("<bitmap file=\"tile.png\" id=\"window.normal.") + id + "\"/>");
    }
    xml.write(R"(<color id="wasabi.list.background" value="26,24,22"/></elements>
        <container id="main"><layout id="normal" w="180" h="60">
          <button action="PLAY" image="window.normal.top.left"/>
        </layout></container>
        <groupdef id="wasabi.frame.layout">
          <button action="CLOSE" image="window.normal.button.close" x="-20" relatx="1"/>
        </groupdef>
        <container id="PLEdit" name="Playlist" default_w="430" default_h="242">
          <layout id="normalpl" minimum_w="430" minimum_h="200">
            <button action="PE_LIST" image="window.normal.left" x="-50" y="-30" relatx="1" relaty="1"/>
          </layout>
        </container></WinampAbstractionLayer>)");
    xml.close();
    ModernSkinEngine skin;
    QVERIFY(skin.loadSkin(dir.path()));
    QVERIFY(!skin.layout.hasPlaylist);
    PlaylistWindow pl;
    const QSize classic = pl.size();
    pl.setPlaylistSkin(&skin);
    pl.show();
    QCOMPARE(pl.size(), QSize(430, 242));
    QCOMPARE(pl.frameActionAt({382, 214}), QString("PE_LIST"));
    QVERIFY(pl.listWidget->styleSheet().contains("#1a1816"));
    pl.resize(530, 350);
    QCOMPARE(pl.frameActionAt({482, 322}), QString("PE_LIST"));
    QCOMPARE(pl.frameActionAt({512, 2}), QString("CLOSE"));
    QTest::mouseClick(&pl, Qt::LeftButton, Qt::NoModifier, QPoint(512, 2));
    QVERIFY(pl.isHidden());
    pl.setPlaylistSkin(nullptr);
    QCOMPARE(pl.size(), classic);
    QCOMPARE(pl.listWidget->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    pl.setPlaylistSkin(&skin);
    QCOMPARE(pl.size(), QSize(530, 350));
}

void TestPlaylist::testPlaylistTransactions() {
    QTemporaryDir dir;
    const auto song = makeTinyMp3(dir.filePath("album.mp3"));
    const auto path = dir.filePath("set.m3u8");
    PlaylistWindow pl;
    CueSheet sheet;
    sheet.tracks = {{song, "A", {}, 0, 450}, {song, "B, café", {}, 450, -1}};
    QCOMPARE(pl.addCueTracks(sheet), 2);
    QVERIFY(!pl.loadPlaylistFile(path, true));
    QFile bad(path);
    QVERIFY(bad.open(QIODevice::WriteOnly));
    bad.write("#EXTM3U\nmissing.wav\n");
    bad.close();
    QVERIFY(!pl.loadPlaylistFile(path, true));
    QCOMPARE(pl.trackCount(), 2);
    QVERIFY(!pl.savePlaylistFile(dir.path()));
    QVERIFY(pl.savePlaylistFile(path));
    QVERIFY(pl.loadPlaylistFile(path, true));
    QCOMPARE(pl.trackCount(), 2);
    QCOMPARE(pl.spanAt(0).endMs, qint64(450));
    QCOMPARE(pl.spanAt(1).startMs, qint64(450));
    QCOMPARE(pl.spanAt(1).title, QString("B, café"));
    pl.queueTrack(1);
    pl.queueTrack(0);
    pl.reverseList();
    QCOMPARE(pl.queuedTrack(true), 0);
    QCOMPARE(pl.queuedTrack(true), 1);
    QCOMPARE(pl.queuedTrack(), -1);
    pl.clearPlaylist();
    QVERIFY(pl.savePlaylistFile(path));
    pl.addTrack(song);
    QVERIFY(pl.loadPlaylistFile(path, true));
    QCOMPARE(pl.trackCount(), 0);
}

void TestPlaylist::testClearDuringScan() {
    QTemporaryDir dir;
    QVERIFY(!makeTinyMp3(dir.filePath("one.mp3")).isEmpty());
    PlaylistWindow pl;
    pl.addFolderAsync(dir.path(), true);
    pl.clearPlaylist();
    QTRY_VERIFY(pl.folderScanThreads.isEmpty());
    QCOMPARE(pl.trackCount(), 0);
    pl.addFolderAsync(dir.path());
    pl.addFolderAsync(dir.path());
    QTRY_COMPARE(pl.trackCount(), 2);
}

void TestPlaylist::testCueEdits() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = makeTinyMp3(dir.filePath("album.mp3"));
    QVERIFY(!path.isEmpty());
    CueSheet sheet;
    sheet.tracks = {{path, "First", {}, 0, 800},
                    {path, "Copy", {}, 0, 800},
                    {path, "Second", {}, 800, 1600},
                    {path, "Final", {}, 1600, -1}};
    PlaylistWindow pl;
    pl.setRecycleBinEnabled(true);
    QCOMPARE(pl.addCueTracks(sheet), 4);
    pl.addTrack("https://example.com/song");
    pl.addTrack("https://example.com/song");
    pl.setCurrentTrackIndex(2);
    pl.notePlayingTrack(path);
    pl.removeDuplicates();
    QCOMPARE(pl.trackCount(), 4);
    QCOMPARE(pl.trackSpans.size(), pl.trackCount());
    QCOMPARE(pl.trackDurations.size(), pl.trackCount());
    QCOMPARE(pl.spanAt(0).title, QString("First"));
    QCOMPARE(pl.spanAt(1).title, QString("Second"));
    QCOMPARE(pl.spanAt(2).title, QString("Final"));
    QCOMPARE(pl.playingTrackIndex(), 1);
    QCOMPARE(pl.trackAt(3), QString("https://example.com/song"));
    QVERIFY(pl.spanAt(3).title.isEmpty());
    pl.listWidget->item(1)->setSelected(true);
    pl.removeSelected();
    QCOMPARE(pl.playingTrackIndex(), -1);
    pl.restoreLastRemoved();
    QCOMPARE(pl.playingTrackIndex(), 1);
    QCOMPARE(pl.spanAt(1).title, QString("Second"));
    QCOMPARE(pl.spanAt(1).startMs, qint64(800));
    QCOMPARE(pl.spanAt(1).endMs, qint64(1600));
    QCOMPARE(pl.durationAt(1), qint64(800));
    QTRY_VERIFY(!pl.durationProbeActive);
    QVERIFY(pl.durationAt(2) > 0);
    QCOMPARE(pl.durationAt(1), qint64(800));
}

void TestPlaylist::testRestoreAfterProbe() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = makeTinyMp3(dir.filePath("song.mp3"));
    PlaylistWindow pl;
    pl.setRecycleBinEnabled(true);
    pl.addTrack(path);
    QVERIFY(pl.durationProbeActive);
    pl.listWidget->item(0)->setSelected(true);
    pl.removeSelected();
    QTRY_VERIFY(!pl.durationProbeActive);
    pl.restoreLastRemoved();
    QTRY_VERIFY(pl.durationAt(0) > 0);
    const auto measured = pl.durationAt(0);
    pl.listWidget->item(0)->setSelected(true);
    pl.removeSelected();
    pl.restoreLastRemoved();
    QCOMPARE(pl.durationAt(0), measured);
    QVERIFY(!pl.durationProbeActive);
}

void TestPlaylist::testDurationProbeOneAtATime() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPath = makeTinyMp3(dir.filePath(QStringLiteral("a.mp3")));
    const QString secondPath = makeTinyMp3(dir.filePath(QStringLiteral("b.mp3")));
    QVERIFY(!firstPath.isEmpty());
    QVERIFY(!secondPath.isEmpty());

    const QString ini = dir.filePath(QStringLiteral("playlist.ini"));
    {
        QSettings saved(ini, QSettings::IniFormat);
        saved.beginGroup(QStringLiteral("Playlist"));
        saved.setValue(QStringLiteral("trackList"),
                       QStringList() << firstPath
                                     << QStringLiteral("http://example.com/stream.mp3")
                                     << secondPath);
        saved.endGroup();
    }

    PlaylistWindow playlist;
    QSettings loaded(ini, QSettings::IniFormat);
    playlist.loadSettings(loaded);
    QCOMPARE(playlist.trackCount(), 3);
    QVERIFY(playlist.durationProbeActive);
    QCOMPARE(playlist.durationProbePath, firstPath);
    QCOMPARE(playlist.durationProbeQueue, QStringList() << secondPath);
    QVERIFY(playlist.durationProbeTimer);
    QVERIFY(playlist.durationProbeTimer->isActive());

    const quint64 serial = playlist.durationProbeSerial;
    playlist.onDurationProbeTimeout();
    QVERIFY(playlist.durationProbeTimer->isActive());
    QCOMPARE(playlist.durationProbePath, secondPath);
    QVERIFY(playlist.durationProbeQueue.isEmpty());
    QVERIFY(playlist.durationProbeSerial != serial);
    QVERIFY(playlist.trackDurations.at(0) > 0);

    // cancelDurationProbes must drop the in-flight path; a late timeout is a no-op.
    playlist.cancelDurationProbes();
    QVERIFY(playlist.durationProbePath.isEmpty());
    QVERIFY(!playlist.durationProbeActive);
    playlist.onDurationProbeTimeout();
    QVERIFY(playlist.durationProbePath.isEmpty());
    QVERIFY(playlist.durationProbeQueue.isEmpty());

    // Re-queue both locals and let the event loop finish TagLib probes.
    playlist.durationProbeQueue << firstPath << secondPath;
    playlist.startNextDurationProbe();
    QTRY_VERIFY(!playlist.durationProbeActive);
    QVERIFY(playlist.trackDurations.at(0) > 0);
    QVERIFY(playlist.trackDurations.at(2) > 0);
    QVERIFY(!playlist.totalTimeStr.contains(QStringLiteral("0m 00s")));
}

void TestPlaylist::testSkinResolveAndBitmapFont() {
    QVERIFY(bitmapFontCanRender(QStringLiteral("HELLO 123")));
    QVERIFY(!bitmapFontCanRender(QStringLiteral("ПРИВЕТ")));
    QVERIFY(!bitmapFontCanRender(QStringLiteral("HI ПРИВЕТ")));

    QCOMPARE(resolveSkinForLoad(QString()), QString());
    QCOMPARE(resolveSkinForLoad(QStringLiteral("/no/such/winamp-skin.wsz")), QString());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QCOMPARE(resolveSkinForLoad(dir.path()), dir.path());
}

void TestPlaylist::testSkinArchiveNestedAndRefresh() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString wsz = dir.filePath(QStringLiteral("wa-skin-nested-a421.wsz"));
    QFile zip(wsz);
    QVERIFY(zip.open(QIODevice::WriteOnly));
    zip.write(makeZip({
        {QStringLiteral("Cool/MAIN.BMP"), QByteArray("one"), 0, true},
        {QStringLiteral("Cool/extra/note.txt"), QByteArray("nested"), 0, false},
        {QStringLiteral("Cool/sub/a.txt"), QByteArray("inner"), 0, false},
        {QStringLiteral("Cool/a.txt"), QByteArray("outer"), 0, false},
    }));
    zip.close();

    const QString root = extractSkinArchive(wsz);
    QVERIFY2(!root.isEmpty(), "extract failed");
    QVERIFY(QFileInfo(root).fileName() == QLatin1String("Cool"));
    QFile bmp(root + QStringLiteral("/MAIN.BMP"));
    QVERIFY(bmp.open(QIODevice::ReadOnly));
    QCOMPARE(bmp.readAll(), QByteArray("one"));
    bmp.close();
    QFile note(root + QStringLiteral("/extra/note.txt"));
    QVERIFY(note.open(QIODevice::ReadOnly));
    QCOMPARE(note.readAll(), QByteArray("nested"));
    note.close();
    QVERIFY(QFile::exists(root + QStringLiteral("/a.txt")));
    QVERIFY(QFile::exists(root + QStringLiteral("/sub/a.txt")));

    QVERIFY(zip.open(QIODevice::WriteOnly | QIODevice::Truncate));
    zip.write(makeZip({
        {QStringLiteral("Cool/MAIN.BMP"), QByteArray("two"), 0, false},
    }));
    zip.close();
    const QString again = extractSkinArchive(wsz);
    QCOMPARE(QFileInfo(again).fileName(), QStringLiteral("Cool"));
    QFile bmp2(again + QStringLiteral("/MAIN.BMP"));
    QVERIFY(bmp2.open(QIODevice::ReadOnly));
    QCOMPARE(bmp2.readAll(), QByteArray("two"));
    bmp2.close();
    QVERIFY(!QFile::exists(again + QStringLiteral("/extra/note.txt")));

    const QString escape = dir.filePath(QStringLiteral("wa-skin-escape-a421.wsz"));
    QFile bad(escape);
    QVERIFY(bad.open(QIODevice::WriteOnly));
    bad.write(makeZip({
        {QStringLiteral("../wa-skin-escaped-a421.txt"), QByteArray("nope"), 0, false},
    }));
    bad.close();
    QVERIFY(extractSkinArchive(escape).isEmpty());
    QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("wa-skin-escaped-a421.txt"))));
    QVERIFY(!QFile::exists(QDir::homePath() + QStringLiteral("/wa-skin-escaped-a421.txt")));

    const QString bomb = dir.filePath(QStringLiteral("wa-skin-bomb-a421.wsz"));
    QFile huge(bomb);
    QVERIFY(huge.open(QIODevice::WriteOnly));
    huge.write(makeZip({
        {QStringLiteral("MAIN.BMP"), QByteArray("x"), 200u * 1024u * 1024u, false},
    }));
    huge.close();
    QVERIFY(extractSkinArchive(bomb).isEmpty());

    QDir(QFileInfo(root).absolutePath()).removeRecursively();
    QDir(QDir::homePath() + QStringLiteral("/.cache/winamp/skins/wa-skin-escape-a421")).removeRecursively();
    QDir(QDir::homePath() + QStringLiteral("/.cache/winamp/skins/wa-skin-bomb-a421")).removeRecursively();
}

void TestPlaylist::testCueParserAndBoundaries() {
    const QByteArray latin = QByteArray(
        "PERFORMER \"Album\"\n"
        "FILE \"album.wav\" WAVE\n"
        "TRACK 01 AUDIO\n"
        "TITLE \"One\"\n"
        "PERFORMER \"A\"\n"
        "INDEX 01 00:00:00\n"
        "TRACK 02 AUDIO\n"
        "TITLE \"Tw") + QByteArray("\xE9") + QByteArray(
        "\"\n"
        "INDEX 00 00:59:00\n"
        "INDEX 01 01:00:00\n"
        "TRACK 03 AUDIO\n"
        "TITLE \"Three\"\n"
        "INDEX 01 01:30:37\n");
    CueSheet sheet;
    QString error;
    QVERIFY(parseCueSheet(latin, QStringLiteral("/music/album.cue"), &sheet, &error));
    QCOMPARE(sheet.tracks.size(), 3);
    QCOMPARE(sheet.tracks[0].audioFile, QStringLiteral("/music/album.wav"));
    QCOMPARE(sheet.tracks[0].performer, QStringLiteral("A"));
    QCOMPARE(sheet.tracks[0].title, QStringLiteral("One"));
    QCOMPARE(sheet.tracks[0].startMs, qint64(0));
    QCOMPARE(sheet.tracks[0].endMs, qint64(60000));
    QCOMPARE(sheet.tracks[1].title, QString(QChar(0xE9)).prepend(QStringLiteral("Tw")));
    QCOMPARE(sheet.tracks[1].startMs, qint64(60000));
    QCOMPARE(sheet.tracks[1].endMs, qint64(90493));
    QCOMPARE(sheet.tracks[2].startMs, qint64(90493));
    QCOMPARE(sheet.tracks[2].endMs, qint64(-1));
    QCOMPARE(sheet.tracks[2].performer, QStringLiteral("Album"));

    const QByteArray utf8 = QByteArray("TRACK 01 AUDIO\nTITLE \"Caf\xC3\xA9\"\nINDEX 01 00:00:00\nFILE \"a.wav\" WAVE\n");
    // FILE after TRACK in this sample is ignored for the track already flushed at end.
    CueSheet utf;
    QVERIFY(parseCueSheet(QByteArray("FILE \"a.wav\" WAVE\nTRACK 01 AUDIO\nTITLE \"Caf\xC3\xA9\"\nINDEX 01 00:00:00\n"),
                          QStringLiteral("/tmp/a.cue"), &utf, &error));
    QCOMPARE(utf.tracks[0].title, QStringLiteral("Café"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString audio = dir.filePath(QStringLiteral("album.wav"));
    QFile audioFile(audio);
    QVERIFY(audioFile.open(QIODevice::WriteOnly));
    audioFile.write("x");
    audioFile.close();
    QFile cue(dir.filePath(QStringLiteral("album.cue")));
    QVERIFY(cue.open(QIODevice::WriteOnly));
    cue.write("FILE \"album.wav\" WAVE\n"
              "TRACK 01 AUDIO\nTITLE \"One\"\nPERFORMER \"A\"\nINDEX 01 00:00:00\n"
              "TRACK 02 AUDIO\nTITLE \"Two\"\nINDEX 01 00:01:00\n");
    cue.close();
    QCOMPARE(matchingCueForAudio(audio), cue.fileName());

    WinampWindow *window = nullptr;
    PlaylistWindow playlist(window);
    CueSheet loaded;
    QVERIFY(loadCueSheetFile(cue.fileName(), &loaded, &error));
    QCOMPARE(playlist.addCueTracks(loaded), 2);
    QCOMPARE(playlist.trackCount(), 2);
    QCOMPARE(playlist.trackAt(0), audio);
    QCOMPARE(playlist.trackAt(1), audio);
    QCOMPARE(playlist.spanAt(0).startMs, qint64(0));
    QCOMPARE(playlist.spanAt(0).endMs, qint64(1000));
    QCOMPARE(playlist.spanAt(1).startMs, qint64(1000));
    QCOMPARE(playlist.spanAt(1).endMs, qint64(-1));
    QVERIFY(playlist.spanAt(0).title.contains(QStringLiteral("A - One")));
    playlist.setCurrentTrackIndex(1);
    playlist.notePlayingTrack(audio);
    QCOMPARE(playlist.playingTrackIndex(), 1);

    QSettings settings(dir.filePath(QStringLiteral("winamp.conf")), QSettings::IniFormat);
    playlist.saveSettings(settings);
    settings.sync();
    PlaylistWindow restored(nullptr);
    restored.loadSettings(settings);
    QCOMPARE(restored.trackCount(), 2);
    QCOMPARE(restored.spanAt(0).endMs, qint64(1000));
    QCOMPARE(restored.spanAt(1).startMs, qint64(1000));
    QCOMPARE(restored.spanAt(0).title, playlist.spanAt(0).title);
}

void TestPlaylist::testDiscTocMapping() {
    DiscTocTrack first;
    first.number = 1;
    first.startLsn = 0;
    first.lengthLsn = 75;
    first.title = QStringLiteral("Rock & Roll");
    first.performer = QStringLiteral("Ada");
    DiscTocTrack second;
    second.number = 2;
    second.startLsn = 75;
    second.lengthLsn = 150;
    DiscTocTrack empty;
    empty.number = 3;
    empty.lengthLsn = 0;
    empty.title = QStringLiteral("Skip");
    const QList<DiscPlaylistRow> rows = playlistFromAudioCd(
        QStringLiteral("/dev/sr0"), {first, second, empty});
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows[0].label, QStringLiteral("Ada - Rock & Roll"));
    QCOMPARE(rows[0].durationMs, qint64(1000));
    QCOMPARE(rows[1].label, QStringLiteral("Track 02"));
    QCOMPARE(rows[1].durationMs, qint64(2000));
    QCOMPARE(discSectorsToMs(75 * 60), qint64(60000));

    const CdTrackRef ref = parseCdTrackUrl(rows[0].location);
    QVERIFY(ref.ok);
    QCOMPARE(ref.device, QStringLiteral("/dev/sr0"));
    QCOMPARE(ref.track, 1);
    QCOMPARE(ref.startLsn, 0);
    QCOMPARE(ref.lengthLsn, 75);
    QCOMPARE(ref.label, rows[0].label);
    QVERIFY(isCdTrackLocation(rows[0].location));
    QVERIFY(isDiscLocation(rows[0].location));
    QVERIFY(!isVideoDiscLocation(rows[0].location));

    const CdTrackRef secondRef = parseCdTrackUrl(rows[1].location);
    QCOMPARE(secondRef.startLsn, 75);
    QCOMPARE(secondRef.lengthLsn, 150);
    QCOMPARE(discLocationDurationMs(rows[1].location), qint64(2000));
    QCOMPARE(discLocationLabel(rows[1].location), QStringLiteral("Track 02"));
}

QTEST_MAIN(TestPlaylist)
#include "test_playlist.moc"
