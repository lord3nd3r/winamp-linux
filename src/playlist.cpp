#include "playlist.h"
#include "winamp_window.h"
#include "tag_metadata.h"
#include "cue_sheet.h"
#include "disc.h"
#include <QRandomGenerator>
#include <QSpinBox>
#include <QCheckBox>
#include <QThread>
#include <QDirIterator>
#include <algorithm>
#include <random>

PlaylistWindow::~PlaylistWindow() {
    closing = true;
    cancelDurationProbes();
    if (folderScanAlive)
        folderScanAlive->store(false);
    const QList<QThread *> threads = folderScanThreads;
    folderScanThreads.clear();
    for (QThread *thread : threads) {
        thread->requestInterruption();
        thread->wait();
        delete thread;
    }
}

QString PlaylistWindow::trackDisplayName(int index, const QString &filePath) {
    QString title;
    if (index >= 0 && index < trackSpans.size() && !trackSpans[index].title.isEmpty())
        title = trackSpans[index].title;
    else
        title = TagMetadata::displayTitle(filePath);
    if (!showTrackNumbersInPlaylist) return title;
    return QString("%1. %2").arg(index + 1).arg(title);
}

PlaylistWindow::PlaylistWindow(WinampWindow *parent) : QWidget(nullptr), mainWindow(parent) {
    setMinimumSize(275, 116);
    resize(275, 232);
    setWindowTitle(TR("win.playlist.title", "Winamp Playlist Editor"));
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint);
    
    // Position list widget within the skin frame
    // Titlebar=20px, left border=12px, right border=20px (incl scrollbar), bottom=38px
    listWidget = new PlaylistListWidget(this);
    updateListGeometry();
    applyPlaylistColors();
    listWidget->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    listWidget->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    
    // Enable drag and drop for files. External file drops over the list are rejected by
    // QListWidget (not its item format) and propagate up to this window's dropEvent.
    // Internal reorders are handled by PlaylistListWidget::dropEvent so a Copy drop
    // cannot insert a second row without a matching tracks entry. Drag-out stays a copy.
    setAcceptDrops(true);
    listWidget->setAcceptDrops(true);
    listWidget->setDragEnabled(true);
    listWidget->setDropIndicatorShown(true);
    listWidget->setDragDropMode(QAbstractItemView::DragDrop);
    
    // Enable resizing from edges and corners
    setMouseTracking(true);
    
    // Play the file stored on the row. Indexing tracks[] here crashes once the
    // widget has more rows than tracks (QList::operator[] is asserted).
    connect(listWidget, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        if (!item)
            return;
        const QString path = item->data(Qt::UserRole).toString();
        if (!path.isEmpty())
            emit trackDoubleClicked(path);
    });

    connect(listWidget->model(), &QAbstractItemModel::rowsMoved, this,
            [this](const QModelIndex &, int start, int end, const QModelIndex &, int row) {
        applyRowsMoved(start, end, row);
    });

    // Install event filter for keyboard shortcuts and right-click context menu
    listWidget->installEventFilter(this);
}

static QPoint dropEventPos(const QDropEvent *event) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    return event->position().toPoint();
#else
    return event->pos();
#endif
}

// Show a move cursor for an internal drag without changing the action the
// base handler uses to decide whether the pointer is "on itself". Forcing
// MoveAction first makes QAbstractItemView ignore the hover and keep a stale
// drop indicator. The drop itself is accepted as CopyAction so startDrag does
// not delete the rows after we have already reordered them.
static void showInternalMoveCursor(QDropEvent *event) {
    if (event->isAccepted() && (event->possibleActions() & Qt::MoveAction)) {
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }
}

void PlaylistListWidget::dragEnterEvent(QDragEnterEvent *event) {
    QListWidget::dragEnterEvent(event);
    if (event->source() == this)
        showInternalMoveCursor(event);
}

void PlaylistListWidget::dragMoveEvent(QDragMoveEvent *event) {
    QListWidget::dragMoveEvent(event);
    if (event->source() == this)
        showInternalMoveCursor(event);
}

void PlaylistListWidget::dropEvent(QDropEvent *event) {
    // File-manager drops are not this view's mime type, so dragEnter ignores
    // them and PlaylistWindow::dropEvent adds the files. Anything that still
    // arrives here from outside must not be inserted as a duplicate row.
    if (event->source() != this) {
        event->ignore();
        return;
    }

    auto *playlist = qobject_cast<PlaylistWindow *>(parentWidget());
    if (!playlist) {
        event->ignore();
        return;
    }

    int dest = count();
    const QModelIndex idx = indexAt(dropEventPos(event));
    if (idx.isValid()) {
        switch (dropIndicatorPosition()) {
        case BelowItem:
            dest = idx.row() + 1;
            break;
        case OnViewport:
            dest = count();
            break;
        case AboveItem:
        case OnItem:
        default:
            dest = idx.row();
            break;
        }
    }

    QList<int> rows;
    const QList<QListWidgetItem *> selected = selectedItems();
    rows.reserve(selected.size());
    for (QListWidgetItem *item : selected)
        rows.append(row(item));

    // QListWidget::dropEvent always inserts a MIME copy and never moves.
    playlist->moveTrackRows(rows, dest);
    stopAutoScroll();
    setState(NoState);
    if (viewport())
        viewport()->update();
    event->setDropAction(Qt::CopyAction);
    event->accept();
}

void PlaylistWindow::moveTrackRows(const QList<int> &rowsIn, int destinationRow) {
    if (rowsIn.isEmpty() || tracks.isEmpty() || !listWidget)
        return;

    QList<int> rows = rowsIn;
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    for (int r : rows) {
        if (r < 0 || r >= tracks.size())
            return;
    }
    if (destinationRow < 0)
        destinationRow = 0;
    if (destinationRow > tracks.size())
        destinationRow = tracks.size();

    bool contiguous = true;
    for (int i = 1; i < rows.size(); ++i) {
        if (rows[i] != rows[0] + i) {
            contiguous = false;
            break;
        }
    }
    // Dropping a contiguous block onto itself does not change order.
    if (contiguous && destinationRow >= rows.first() && destinationRow <= rows.last() + 1)
        return;

    while (trackDurations.size() < tracks.size())
        trackDurations.append(0);
    while (trackDurations.size() > tracks.size())
        trackDurations.removeLast();

    QStringList moved;
    QList<qint64> movedDurations;
    QVector<CueSpan> movedSpans;
    moved.reserve(rows.size());
    movedDurations.reserve(rows.size());
    for (int r : rows) {
        moved.append(tracks[r]);
        movedDurations.append(trackDurations[r]);
        movedSpans.append(r < trackSpans.size() ? trackSpans[r] : CueSpan());
    }
    for (int i = rows.size() - 1; i >= 0; --i) {
        const int r = rows[i];
        tracks.removeAt(r);
        trackDurations.removeAt(r);
        if (r < trackSpans.size())
            trackSpans.removeAt(r);
        if (r < destinationRow)
            --destinationRow;
    }
    for (int i = 0; i < moved.size(); ++i) {
        tracks.insert(destinationRow + i, moved[i]);
        trackDurations.insert(destinationRow + i, movedDurations[i]);
        trackSpans.insert(destinationRow + i, i < movedSpans.size() ? movedSpans[i] : CueSpan());
    }

    rebuildListDisplay();
    updateTotalTimeDisplay();
    listWidget->clearSelection();
    for (int i = 0; i < moved.size(); ++i) {
        if (QListWidgetItem *item = listWidget->item(destinationRow + i))
            item->setSelected(true);
    }
    if (destinationRow >= 0 && destinationRow < listWidget->count())
        listWidget->setCurrentRow(destinationRow);
}

void PlaylistWindow::applyRowsMoved(int sourceStart, int sourceEnd, int destinationRow) {
    const int count = sourceEnd - sourceStart + 1;
    if (!listWidget || count <= 0 || listWidget->count() != tracks.size())
        return;
    if (sourceStart < 0 || sourceEnd >= tracks.size())
        return;
    if (destinationRow < 0 || destinationRow > tracks.size())
        return;
    // QListModel::moveRows rejects a destination inside the source block,
    // including a drop just after the block. Those calls do not emit rowsMoved.
    if (destinationRow >= sourceStart && destinationRow <= sourceEnd + 1)
        return;

    while (trackDurations.size() < tracks.size())
        trackDurations.append(0);
    while (trackDurations.size() > tracks.size())
        trackDurations.removeLast();

    // Mirror QListModel::moveRows. The signal's destination may equal size()
    // for an append; QList::move requires the index to be strictly inside.
    int fromRow = sourceStart;
    int dest = destinationRow;
    if (dest < sourceStart)
        fromRow += count - 1;
    else
        --dest;

    int left = count;
    while (left--) {
        if (fromRow < 0 || fromRow >= tracks.size() || dest < 0 || dest >= tracks.size())
            return;
        tracks.move(fromRow, dest);
        trackDurations.move(fromRow, dest);
        if (fromRow < trackSpans.size() && dest < trackSpans.size())
            trackSpans.move(fromRow, dest);
    }

    for (int i = 0; i < listWidget->count(); ++i) {
        QListWidgetItem *item = listWidget->item(i);
        if (!item)
            continue;
        item->setText(trackDisplayName(i, item->data(Qt::UserRole).toString()));
    }
}

void PlaylistWindow::applyPlaylistColors() {
    if (g_isModernSkin) {
        listWidget->setStyleSheet(
            QString("QListWidget {"
            "  background-color: #1b1c28;"
            "  color: #c0c0d0;"
            "  border: none;"
            "  font-family: 'Arial', 'Helvetica';"
            "  font-size: 8pt;"
            "  selection-background-color: #3a3b52;"
            "  selection-color: #ffffff;"
            "}"
            "QListWidget::item {"
            "  padding: 1px 2px;"
            "}"
            "QListWidget::item:hover {"
            "  background-color: #2a2b3e;"
            "}")
        );
    } else {
        // Default to the classic Courier New look unless the user opted into a custom font
        // (Preferences > Playlist); playlistFontFamily/playlistFontSize already default to
        // those same values, so this only changes anything once useCustomPlaylistFont is set.
        QString fontFamily = useCustomPlaylistFont ? playlistFontFamily : QStringLiteral("Courier New");
        int fontSize = useCustomPlaylistFont ? playlistFontSize : 8;
        listWidget->setStyleSheet(
            QString("QListWidget {"
            "  background-color: %1;"
            "  color: %2;"
            "  border: none;"
            "  font-family: '%3';"
            "  font-size: %4pt;"
            "  selection-background-color: %5;"
            "  selection-color: %6;"
            "}"
            "QListWidget::item {"
            "  padding: 0px;"
            "}")
            .arg(g_plColors.normBg.name())
            .arg(g_plColors.normal.name())
            .arg(fontFamily)
            .arg(fontSize)
            .arg(g_plColors.selectBg.name())
            .arg(g_plColors.current.name())
        );
    }
}

void PlaylistWindow::updateListGeometry() {
    if (g_isModernSkin) {
        // Modern skin: 6px side borders, ~22px top (titlebar 18 + border 5 - 1), 35px bottom (buttons)
        listWidget->setGeometry(6, 22, width() - 12, height() - 22 - 35);
    } else {
        listWidget->setGeometry(12, 20, width() - 12 - 20, height() - 20 - 38);
    }
}

void PlaylistWindow::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateListGeometry();
}

bool PlaylistWindow::eventFilter(QObject *obj, QEvent *event) {
    if (obj == listWidget) {
        // Right-click on list widget → show context menu
        if (event->type() == QEvent::ContextMenu) {
            QContextMenuEvent *ce = static_cast<QContextMenuEvent*>(event);
            showContextMenu(ce->globalPos());
            return true;
        }
        if (event->type() == QEvent::KeyPress) {
        QKeyEvent *ke = static_cast<QKeyEvent*>(event);
        Qt::KeyboardModifiers mods = ke->modifiers();
        int key = ke->key();

        // Ctrl+E is EasyMove on the main window, not playlist-entry edit.
        if (key == Qt::Key_E && mods == Qt::ControlModifier) {
            if (mainWindow)
                mainWindow->toggleEasyMove();
            return true;
        }

        // Delete — remove selected
        if (key == Qt::Key_Delete && mods == Qt::NoModifier) {
            removeSelected(); return true;
        }
        // Ctrl+Delete — crop to selected
        if (key == Qt::Key_Delete && mods == Qt::ControlModifier) {
            cropSelected(); return true;
        }
        // Ctrl+Shift+Delete — clear playlist
        if (key == Qt::Key_Delete && mods == (Qt::ControlModifier | Qt::ShiftModifier)) {
            clearPlaylist(); return true;
        }
        // Alt+Delete — remove missing/dead files
        if (key == Qt::Key_Delete && mods == Qt::AltModifier) {
            removeDeadFiles(); return true;
        }
        // Enter — play selected
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            int row = listWidget->currentRow();
            if (row >= 0 && row < tracks.size())
                emit trackDoubleClicked(tracks[row]);
            return true;
        }
        // Ctrl+A — select all
        if (key == Qt::Key_A && mods == Qt::ControlModifier) {
            listWidget->selectAll(); return true;
        }
        // Ctrl+I — invert selection
        if (key == Qt::Key_I && mods == Qt::ControlModifier) {
            for (int i = 0; i < listWidget->count(); i++)
                listWidget->item(i)->setSelected(!listWidget->item(i)->isSelected());
            return true;
        }
        // Ctrl+R — reverse list
        if (key == Qt::Key_R && mods == Qt::ControlModifier) {
            reverseList(); return true;
        }
        // Ctrl+Shift+R — randomize list
        if (key == Qt::Key_R && mods == (Qt::ControlModifier | Qt::ShiftModifier)) {
            randomizeList(); return true;
        }
        // Ctrl+Shift+1 — sort by title
        if (key == Qt::Key_1 && mods == (Qt::ControlModifier | Qt::ShiftModifier)) {
            sortByTitle(); return true;
        }
        // Ctrl+Shift+2 — sort by filename
        if (key == Qt::Key_2 && mods == (Qt::ControlModifier | Qt::ShiftModifier)) {
            sortByFilename(); return true;
        }
        // Ctrl+Shift+3 — sort by path
        if (key == Qt::Key_3 && mods == (Qt::ControlModifier | Qt::ShiftModifier)) {
            sortByPath(); return true;
        }
        // Alt+Up — move selection up
        if (key == Qt::Key_Up && mods == Qt::AltModifier) {
            moveSelectedUp(); return true;
        }
        // Alt+Down — move selection down
        if (key == Qt::Key_Down && mods == Qt::AltModifier) {
            moveSelectedDown(); return true;
        }
        // Ctrl+F — explore folder
        if (key == Qt::Key_F && mods == Qt::ControlModifier) {
            exploreFolderOfSelected(); return true;
        }
        // Ctrl+N — new playlist
        if (key == Qt::Key_N && mods == Qt::ControlModifier) {
            clearPlaylist(); return true;
        }
        // Ctrl+O — open playlist
        if (key == Qt::Key_O && mods == Qt::ControlModifier) {
            showListMenu(QCursor::pos()); return true;
        }
        // Ctrl+S — save playlist
        if (key == Qt::Key_S && mods == Qt::ControlModifier) {
            // Trigger save directly
            QString fileName = QFileDialog::getSaveFileName(this, "Save Playlist", "",
                "M3U Playlist (*.m3u);;M3U8 Playlist (*.m3u8);;All Files (*)");
            if (!fileName.isEmpty()) {
                QFile file(fileName);
                if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    QTextStream out(&file);
                    out << "#EXTM3U\n";
                    for (int i = 0; i < tracks.size(); i++) {
                        qint64 durSec = (i < trackDurations.size()) ? trackDurations[i] / 1000 : -1;
                        QString title = QFileInfo(tracks[i]).baseName();
                        out << "#EXTINF:" << durSec << "," << title << "\n";
                        out << tracks[i] << "\n";
                    }
                    file.close();
                } else {
                    QMessageBox::warning(this, "Save Playlist", "Could not save playlist:\n" + file.errorString());
                }
            }
            return true;
        }
        // Ctrl+Alt+G — generate HTML playlist
        if (key == Qt::Key_G && mods == (Qt::ControlModifier | Qt::AltModifier)) {
            generateHtmlPlaylist(); return true;
        }
        // L — add file(s)
        if (key == Qt::Key_L && mods == Qt::NoModifier) {
            showAddMenu(QCursor::pos()); return true;
        }
        // Home — scroll to top
        if (key == Qt::Key_Home && mods == Qt::NoModifier) {
            listWidget->scrollToTop();
            if (listWidget->count() > 0) listWidget->setCurrentRow(0);
            return true;
        }
        // End — scroll to bottom
        if (key == Qt::Key_End && mods == Qt::NoModifier) {
            listWidget->scrollToBottom();
            if (listWidget->count() > 0) listWidget->setCurrentRow(listWidget->count() - 1);
            return true;
        }
        } // end KeyPress
    } // end obj == listWidget
    return QWidget::eventFilter(obj, event);
}

// ---- Playlist operation helpers (used by menus and keyboard shortcuts) ----

void PlaylistWindow::removeSelected() {
    QList<int> rows;
    for (QListWidgetItem *item : listWidget->selectedItems())
        rows.append(listWidget->row(item));
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    for (int row : rows) {
        if (row >= 0 && row < tracks.size()) {
            if (playlistRecycleBinEnabled) {
                removedTracksStack.append(qMakePair(row, tracks[row]));
                while (removedTracksStack.size() > 20)
                    removedTracksStack.removeFirst();
            }
            tracks.removeAt(row);
            if (row < trackDurations.size())
                trackDurations.removeAt(row);
            if (row < trackSpans.size())
                trackSpans.removeAt(row);
        }
    }
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::restoreLastRemoved() {
    if (removedTracksStack.isEmpty()) return;
    auto entry = removedTracksStack.takeLast();
    int idx = qBound(0, entry.first, tracks.size());
    tracks.insert(idx, entry.second);
    trackDurations.insert(qMin(idx, trackDurations.size()), 0);
    trackSpans.insert(qMin(idx, trackSpans.size()), CueSpan());
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::cropSelected() {
    QList<QListWidgetItem*> selectedItems = listWidget->selectedItems();
    QStringList newTracks;
    QList<qint64> newDurations;
    for (QListWidgetItem *item : selectedItems) {
        int row = listWidget->row(item);
        if (row >= 0 && row < tracks.size()) {
            newTracks.append(tracks[row]);
            newDurations.append(row < trackDurations.size() ? trackDurations[row] : 0);
        }
    }
    QVector<CueSpan> newSpans;
    for (QListWidgetItem *item : selectedItems) {
        const int row = listWidget->row(item);
        newSpans.append(row >= 0 && row < trackSpans.size() ? trackSpans[row] : CueSpan());
    }
    tracks = newTracks;
    trackDurations = newDurations;
    trackSpans = newSpans;
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::removeDeadFiles() {
    for (int i = tracks.size() - 1; i >= 0; i--) {
        if (!isRemoteMediaLocation(tracks[i]) && !isDiscLocation(tracks[i]) && !QFile::exists(tracks[i])) {
            tracks.removeAt(i);
            if (i < trackDurations.size())
                trackDurations.removeAt(i);
            if (i < trackSpans.size())
                trackSpans.removeAt(i);
        }
    }
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::moveSelectedUp() {
    QList<int> rows;
    for (QListWidgetItem *item : listWidget->selectedItems())
        rows.append(listWidget->row(item));
    std::sort(rows.begin(), rows.end());
    if (rows.isEmpty() || rows.first() == 0) return;
    for (int row : rows) {
        if (row > 0 && row < tracks.size()) {
            tracks.swapItemsAt(row, row - 1);
            if (row < trackDurations.size() && row - 1 < trackDurations.size())
                trackDurations.swapItemsAt(row, row - 1);
            if (row < trackSpans.size() && row - 1 < trackSpans.size())
                trackSpans.swapItemsAt(row, row - 1);
        }
    }
    rebuildListDisplay();
    // Re-select moved items
    for (int row : rows) {
        if (row - 1 >= 0 && row - 1 < listWidget->count())
            listWidget->item(row - 1)->setSelected(true);
    }
    listWidget->setCurrentRow(rows.first() - 1);
}

void PlaylistWindow::moveSelectedDown() {
    QList<int> rows;
    for (QListWidgetItem *item : listWidget->selectedItems())
        rows.append(listWidget->row(item));
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    if (rows.isEmpty() || rows.first() >= tracks.size() - 1) return;
    for (int row : rows) {
        if (row >= 0 && row + 1 < tracks.size()) {
            tracks.swapItemsAt(row, row + 1);
            if (row < trackDurations.size() && row + 1 < trackDurations.size())
                trackDurations.swapItemsAt(row, row + 1);
            if (row < trackSpans.size() && row + 1 < trackSpans.size())
                trackSpans.swapItemsAt(row, row + 1);
        }
    }
    rebuildListDisplay();
    for (int row : rows) {
        if (row + 1 < listWidget->count())
            listWidget->item(row + 1)->setSelected(true);
    }
    std::sort(rows.begin(), rows.end());
    listWidget->setCurrentRow(rows.first() + 1);
}

static void permutePlaylist(QList<QString> *tracks, QList<qint64> *durations, QVector<CueSpan> *spans,
                            const QVector<int> &order) {
    QList<QString> nt;
    QList<qint64> nd;
    QVector<CueSpan> ns;
    for (int i : order) {
        nt.append((*tracks)[i]);
        nd.append(i < durations->size() ? (*durations)[i] : 0);
        ns.append(i < spans->size() ? (*spans)[i] : CueSpan());
    }
    *tracks = nt;
    *durations = nd;
    *spans = ns;
}

void PlaylistWindow::sortByTitle() {
    QVector<int> order(tracks.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [this](int a, int b) {
        const QString ta = (a < trackSpans.size() && !trackSpans[a].title.isEmpty())
            ? trackSpans[a].title : TagMetadata::sortTitleKey(tracks[a]);
        const QString tb = (b < trackSpans.size() && !trackSpans[b].title.isEmpty())
            ? trackSpans[b].title : TagMetadata::sortTitleKey(tracks[b]);
        return ta < tb;
    });
    permutePlaylist(&tracks, &trackDurations, &trackSpans, order);
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::sortByFilename() {
    QVector<int> order(tracks.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [this](int a, int b) {
        return playlistEntryLabel(tracks[a]).toLower() < playlistEntryLabel(tracks[b]).toLower();
    });
    permutePlaylist(&tracks, &trackDurations, &trackSpans, order);
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::sortByPath() {
    QVector<int> order(tracks.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [this](int a, int b) {
        return playlistSortLabel(tracks[a]) < playlistSortLabel(tracks[b]);
    });
    permutePlaylist(&tracks, &trackDurations, &trackSpans, order);
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::reverseList() {
    std::reverse(tracks.begin(), tracks.end());
    std::reverse(trackDurations.begin(), trackDurations.end());
    std::reverse(trackSpans.begin(), trackSpans.end());
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::randomizeList() {
    QVector<int> order(tracks.size());
    for (int i = 0; i < order.size(); ++i)
        order[i] = i;
    std::random_device rd;
    std::mt19937 g(rd());
    std::shuffle(order.begin(), order.end(), g);
    permutePlaylist(&tracks, &trackDurations, &trackSpans, order);
    rebuildListDisplay();
    updateTotalTimeDisplay();
}

void PlaylistWindow::exploreFolderOfSelected() {
    int row = listWidget->currentRow();
    if (row >= 0 && row < tracks.size()) {
        if (isRemoteMediaLocation(tracks[row])) return;
        QString folder = QFileInfo(tracks[row]).absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
    }
}

void PlaylistWindow::generateHtmlPlaylist() {
    QString fileName = QFileDialog::getSaveFileName(this, "Generate HTML Playlist", "",
        "HTML Files (*.html);;All Files (*)");
    if (fileName.isEmpty()) return;
    QFile file(fileName);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return;
    QTextStream out(&file);
    out << "<html><head><title>Winamp Generated Playlist</title>\n";
    out << "<style>body{background:#000;color:#0f0;font-family:monospace;}";
    out << "table{border-collapse:collapse;width:100%;}";
    out << "td{padding:2px 8px;border-bottom:1px solid #333;}";
    out << "tr:hover{background:#003;}h1{color:#0f0;}</style></head>\n";
    out << "<body><h1>Winamp Playlist</h1>\n";
    out << "<p>" << tracks.size() << " tracks</p>\n";
    out << "<table><tr><th>#</th><th>Title</th><th>File</th></tr>\n";
    for (int i = 0; i < tracks.size(); i++) {
        out << "<tr><td>" << (i+1) << "</td><td>" 
            << QFileInfo(tracks[i]).baseName().toHtmlEscaped() 
            << "</td><td>" << tracks[i].toHtmlEscaped() << "</td></tr>\n";
    }
    out << "</table></body></html>\n";
    file.close();
    // Open it in default browser
    QDesktopServices::openUrl(QUrl::fromLocalFile(fileName));
}

void PlaylistWindow::updateTotalTimeDisplay() {
    qint64 totalMilliseconds = 0;
    for (qint64 duration : trackDurations) {
        totalMilliseconds += duration;
    }

    qint64 totalSeconds = totalMilliseconds / 1000;
    int hours = totalSeconds / 3600;
    int minutes = (totalSeconds % 3600) / 60;
    int seconds = totalSeconds % 60;

    if (hours > 0) {
        totalTimeStr = QString("%1 tracks, %2h %3m %4s").arg(tracks.size()).arg(hours).arg(minutes, 2, 10, QChar('0')).arg(seconds, 2, 10, QChar('0'));
    } else {
        totalTimeStr = QString("%1 tracks, %2m %3s").arg(tracks.size()).arg(minutes).arg(seconds, 2, 10, QChar('0'));
    }
    
    // Request a repaint to show the new time
    update();
}

int PlaylistWindow::addPlaylistText(const QByteArray &data, const QUrl &base) {
    const int before = tracks.size();
    const QStringList entries = playlistEntries(data, base);
    for (const QString &entry : entries)
        addTrack(entry);
    return tracks.size() - before;
}

void PlaylistWindow::addTrack(const QString &filePath) {
    QString location = filePath.trimmed();
    if (location.isEmpty()) return;

    bool remote = isRemoteMediaLocation(location);
    const bool disc = isDiscLocation(location);
    QFileInfo fileInfo(location);
    if (!remote && !disc && !fileInfo.exists()) return;

    QListWidgetItem *item = new QListWidgetItem(trackDisplayName(tracks.size(), location));
    item->setData(Qt::UserRole, location); // Store full location for drag-out
    listWidget->addItem(item);
    tracks.append(location);
    trackSpans.append(CueSpan());
    trackDurations.append(0); // Start with 0, probe async
    if (disc) {
        CueSpan span;
        span.title = discLocationLabel(location);
        trackSpans.last() = span;
        trackDurations.last() = discLocationDurationMs(location);
        item->setText(trackDisplayName(tracks.size() - 1, location));
        updateTotalTimeDisplay();
        return;
    }
    updateTotalTimeDisplay();

    if (remote) return;

    // Queue async duration probe (non-blocking — replaces old QEventLoop pattern)
    durationProbeQueue.append(location);
    if (!durationProbeActive) {
        startNextDurationProbe();
    }
}

CueSpan PlaylistWindow::spanAt(int index) const {
    if (index >= 0 && index < trackSpans.size())
        return trackSpans[index];
    return CueSpan();
}

int PlaylistWindow::addCueTracks(const CueSheet &sheet) {
    int added = 0;
    for (const CueTrack &track : sheet.tracks) {
        if (track.audioFile.isEmpty() || !QFile::exists(track.audioFile))
            continue;
        QString label = track.title;
        if (!track.performer.isEmpty())
            label = track.performer + QStringLiteral(" - ") + track.title;
        tracks.append(track.audioFile);
        CueSpan span;
        span.startMs = track.startMs;
        span.endMs = track.endMs;
        span.title = label;
        trackSpans.append(span);
        const qint64 dur = track.endMs >= 0 ? qMax(0LL, track.endMs - track.startMs) : 0;
        trackDurations.append(dur);
        auto *item = new QListWidgetItem(trackDisplayName(tracks.size() - 1, track.audioFile));
        item->setData(Qt::UserRole, track.audioFile);
        listWidget->addItem(item);
        ++added;
        if (track.endMs < 0) {
            durationProbeQueue.append(track.audioFile);
            if (!durationProbeActive)
                startNextDurationProbe();
        }
    }
    updateTotalTimeDisplay();
    return added;
}

void PlaylistWindow::addFolderAsync(const QString &dirPath, bool autoPlay) {
    const auto alive = folderScanAlive;
    QThread *thread = QThread::create([this, alive, dirPath, autoPlay]() {
        QDirIterator it(dirPath, {"*.mp3", "*.wav", "*.flac", "*.ogg", "*.m4a", "*.aac", "*.wma", "*.opus",
                                 "*.avi", "*.mkv", "*.mp4", "*.m4v", "*.webm", "*.mov", "*.mpg", "*.mpeg", "*.wmv", "*.ogv"},
                        QDir::Files, QDirIterator::Subdirectories);
        QStringList files;
        while (it.hasNext()) {
            if (!alive->load() || QThread::currentThread()->isInterruptionRequested())
                return;
            files.append(it.next());
        }
        if (!alive->load() || QThread::currentThread()->isInterruptionRequested())
            return;
        std::sort(files.begin(), files.end());
        if (!alive->load())
            return;

        QMetaObject::invokeMethod(this, [this, alive, files, autoPlay]() {
            if (!alive->load())
                return;
            int startIdx = tracks.size();
            for (const QString &file : files) {
                addTrack(file);
            }
            if (autoPlay && startIdx < tracks.size()) {
                setCurrentTrackIndex(startIdx);
                if (mainWindow)
                    mainWindow->playTrack(tracks[startIdx]);
            }
        }, Qt::QueuedConnection);
    });

    folderScanThreads.append(thread);
    connect(thread, &QThread::finished, this, [this, thread]() {
        folderScanThreads.removeAll(thread);
        thread->deleteLater();
    });
    thread->start();
}

void PlaylistWindow::startNextDurationProbe() {
    if (closing)
        return;
    if (!durationProbePath.isEmpty())
        return; // one probe in flight
    if (durationProbeQueue.isEmpty()) {
        durationProbeActive = false;
        if (durationProbeTimer)
            durationProbeTimer->stop();
        return;
    }
    durationProbeActive = true;
    durationProbePath = durationProbeQueue.takeFirst();
    ++durationProbeSerial;

    if (!durationProbeTimer) {
        durationProbeTimer = new QTimer(this);
        durationProbeTimer->setSingleShot(true);
        connect(durationProbeTimer, &QTimer::timeout, this, &PlaylistWindow::onDurationProbeTimeout);
    }
    // Defer TagLib to the next event-loop tick so addTrack/loadSettings stay
    // responsive, and so only one file is measured at a time.
    durationProbeTimer->start(0);
}

void PlaylistWindow::cancelDurationProbes() {
    durationProbeQueue.clear();
    durationProbePath.clear();
    ++durationProbeSerial;
    durationProbeActive = false;
    if (durationProbeTimer)
        durationProbeTimer->stop();
}

void PlaylistWindow::onDurationProbeTimeout() {
    if (closing || durationProbePath.isEmpty())
        return;
    const quint64 serial = durationProbeSerial;
    const QString path = durationProbePath;
    // TagLib Fast — independent of Qt Multimedia / FFmpeg, which often still
    // reports duration 0 at LoadedMedia and left playlist totals at 0M 00S.
    const qint64 ms = TagMetadata::mediaLengthMs(path);
    if (closing || serial != durationProbeSerial || durationProbePath != path)
        return;
    if (ms > 0) {
        bool changed = false;
        for (int i = 0; i < tracks.size(); ++i) {
            if (tracks[i] != path || i >= trackDurations.size())
                continue;
            if (i < trackSpans.size() && trackSpans[i].endMs >= 0)
                continue;
            const qint64 start = i < trackSpans.size() ? trackSpans[i].startMs : 0;
            trackDurations[i] = qMax(qint64(0), ms - start);
            changed = true;
        }
        if (changed)
            updateTotalTimeDisplay();
    }
    if (serial != durationProbeSerial || durationProbePath != path)
        return;
    durationProbePath.clear();
    startNextDurationProbe();
}

void PlaylistWindow::clearPlaylist() {
    cancelDurationProbes();
    listWidget->clear();
    tracks.clear();
    trackDurations.clear();
    trackSpans.clear();
    updateTotalTimeDisplay();
}

void PlaylistWindow::paintEvent(QPaintEvent *event) {
    Q_UNUSED(event);
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, false);
    
    // ---- Modern skin mode ----
    if (g_isModernSkin && g_modernSkin) {
        paintModernPlaylist(painter);
        return;
    }
    
    auto &bmp = WinampBitmaps::instance();
    int w = width();
    int h = height();
    
    if (bmp.pledit.isNull()) {
        painter.fillRect(rect(), QColor(0, 0, 0));
        painter.setPen(QColor(0, 255, 0));
        painter.setFont(QFont("Tahoma", 7, QFont::Bold));
        painter.drawText(6, 10, "Winamp Playlist Editor");
        return;
    }
    
    // ---- Shade mode: 14px bar from pledit.bmp — left cap (72,42) 25x14, filler (72,57),
    // right cap with grip/unshade/close (99,42) active or (99,57) inactive, 50x14.
    // Shows the current track and its length in text.bmp glyphs.
    if (shadeMode) {
        painter.drawPixmap(0, 0, bmp.pledit, 72, 42, 25, 14);
        for (int fx = 25; fx < w - 50; fx += 25)
            painter.drawPixmap(fx, 0, bmp.pledit, 72, 57, qMin(25, w - 50 - fx), 14);
        painter.drawPixmap(w - 50, 0, bmp.pledit, 99, isActiveWindow() ? 42 : 57, 50, 14);
        int idx = currentTrackIndex();
        if (idx >= 0 && idx < tracks.size()) {
            qint64 ms = idx < trackDurations.size() ? trackDurations[idx] : 0;
            QString time = ms > 0 ? QString("%1:%2").arg(ms / 60000).arg(ms / 1000 % 60, 2, 10, QChar('0'))
                                  : QString();
            int timeX = w - 30 - time.length() * 5;   // right cap's first 20px are plain
            painter.save();
            painter.setClipRect(5, 0, timeX - 10, 14);
            drawText(painter, listWidget->item(idx)->text().toUpper(), 5, 4);
            painter.restore();
            drawText(painter, time, timeX, 4);
        }
        return;
    }

    // === Compose playlist skin from Pledit.bmp sprite pieces ===
    
    // --- Titlebar (20px tall) ---
    bool active = isActiveWindow();
    int tbRow = active ? 0 : 21;  // active at y=0, inactive at y=21
    // Left corner 25x20
    painter.drawPixmap(0, 0, bmp.pledit, 0, tbRow, 25, 20);
    // Title text area 100x20 (centered)
    int titleMid = (w - 100) / 2;
    painter.drawPixmap(titleMid, 0, bmp.pledit, 26, tbRow, 100, 20);
    // Fill between left corner and title with filler tile
    for (int fx = 25; fx < titleMid; fx += 25)
        painter.drawPixmap(fx, 0, bmp.pledit, 127, tbRow, qMin(25, titleMid - fx), 20);
    // Fill between title and right corner with filler tile  
    for (int fx = titleMid + 100; fx < w - 25; fx += 25)
        painter.drawPixmap(fx, 0, bmp.pledit, 127, tbRow, qMin(25, w - 25 - fx), 20);
    // Right corner 25x20
    painter.drawPixmap(w - 25, 0, bmp.pledit, 153, tbRow, 25, 20);
    
    // --- Side borders (between titlebar and bottom bar) ---
    int bodyTop = 20;
    int bodyBottom = h - 38;  // bottom bar is 38px
    // Left border: 12px wide, tile 29px tall from (0,42)
    for (int fy = bodyTop; fy < bodyBottom; fy += 29)
        painter.drawPixmap(0, fy, bmp.pledit, 0, 42, 12, qMin(29, bodyBottom - fy));
    // Right border: 5+7=12px wide, from (31,42) and (44,42)
    for (int fy = bodyTop; fy < bodyBottom; fy += 29) {
        int tileH = qMin(29, bodyBottom - fy);
        painter.drawPixmap(w - 20, fy, bmp.pledit, 31, 42, 5, tileH);   // left part of right border
        painter.drawPixmap(w - 15, fy, bmp.pledit, 36, 42, 8, tileH);   // scrollbar track area
        painter.drawPixmap(w - 7, fy, bmp.pledit, 44, 42, 7, tileH);    // right part
    }
    
    // --- Body fill (black background for track list area) ---
    painter.fillRect(12, bodyTop, w - 12 - 20, bodyBottom - bodyTop, QColor(0, 0, 0));
    
    // --- Scrollbar track and thumb (right side) ---
    // Matching Windows draw_pe_vslide() at draw_pe.cpp line 213
    int scrollX = w - 15;
    int scrollTop = bodyTop;
    int scrollBottom = bodyBottom;
    int trackH = scrollBottom - scrollTop;
    int thumbH = 18;
    
    // Draw scrollbar track background (already tiled in border loop above)
    // Calculate thumb position based on QListWidget scroll position
    int thumbY = scrollTop;
    if (listWidget && listWidget->count() > 0) {
        QScrollBar *vsb = listWidget->verticalScrollBar();
        if (vsb && vsb->maximum() > 0) {
            // Calculate thumb position: map scrollbar value to track position
            int scrollRange = vsb->maximum() - vsb->minimum();
            int thumbRange = trackH - thumbH;
            if (scrollRange > 0 && thumbRange > 0) {
                thumbY = scrollTop + (vsb->value() * thumbRange) / scrollRange;
            }
        }
    }
    
    // Draw thumb sprite (8x18 at Pledit.bmp (52,53) normal, (61,53) pressed)
    painter.drawPixmap(scrollX, thumbY, bmp.pledit, 52, 53, 8, thumbH);
    
    // --- Bottom bar (38px tall) ---
    // Bottom left 125x38 from (0,72)
    painter.drawPixmap(0, bodyBottom, bmp.pledit, 0, 72, 125, 38);
    // Bottom right 150x38 from (126,72)
    painter.drawPixmap(w - 150, bodyBottom, bmp.pledit, 126, 72, 150, 38);
    // Fill middle with filler tile 25x38 from (179,0)
    for (int fx = 125; fx < w - 150; fx += 25)
        painter.drawPixmap(fx, bodyBottom, bmp.pledit, 179, 0, qMin(25, w - 150 - fx), 38);
    
    // --- Total time text at bottom ---
    drawText(painter, totalTimeStr.toUpper(), w - 143, h - 28);
    
    // --- Bottom buttons (ADD/REM/SEL/MISC/LIST) from Pledit.bmp ---
    // Matches Windows draw_pe.cpp button drawing - show normal state only
    // (Popup menu states are rendered dynamically when clicked, not in paintEvent)
    int btnY = h - 30;
    // ADD button at x=14 - show "file" normal state
    painter.drawPixmap(14, btnY, bmp.pledit, 0, 149, 22, 18);
    
    // REM button at x=43 - show "remove sel" normal state
    painter.drawPixmap(43, btnY, bmp.pledit, 54, 149, 22, 18);
    
    // SEL button at x=72 - show "all" normal state
    painter.drawPixmap(72, btnY, bmp.pledit, 104, 149, 22, 18);
    
    // MISC button at x=101 - show "info" normal state
    painter.drawPixmap(101, btnY, bmp.pledit, 154, 149, 22, 18);
    
    // LIST/FILE button at x=width-44 - show "load" normal state
    painter.drawPixmap(w - 44, btnY, bmp.pledit, 204, 149, 22, 18);
}

void PlaylistWindow::paintModernPlaylist(QPainter &p) {
    auto &ms = *g_modernSkin;
    int w = width();
    int h = height();
    
    // ---- Base texture fill ----
    QPixmap baseTex = ms.getBitmap("wasabi.frame.basetexture");
    if (!baseTex.isNull()) {
        for (int ty = 0; ty < h; ty += baseTex.height())
            for (int tx = 0; tx < w; tx += baseTex.width())
                p.drawPixmap(tx, ty, baseTex);
    } else {
        p.fillRect(0, 0, w, h, QColor(43, 45, 61));
    }
    
    // ---- Titlebar (18px) ----
    QPixmap tbLeft = ms.getBitmap("wasabi.frame.top.left");
    QPixmap tbCenter = ms.getBitmap("wasabi.frame.top");
    QPixmap tbRight = ms.getBitmap("wasabi.frame.top.right");
    
    if (!tbLeft.isNull()) p.drawPixmap(0, 0, tbLeft);
    if (!tbCenter.isNull()) {
        for (int tx = 10; tx < w - 10; tx += tbCenter.width()) {
            int tw = qMin(tbCenter.width(), w - 10 - tx);
            p.drawPixmap(tx, 0, tbCenter, 0, 0, tw, 18);
        }
    }
    if (!tbRight.isNull()) p.drawPixmap(w - 10, 0, tbRight);
    
    // Titlebar text background
    QPixmap tbTextLeft = ms.getBitmap(isActiveWindow() ?
        "wasabi.titlebar.left.active" : "wasabi.titlebar.left.inactive");
    QPixmap tbTextCenter = ms.getBitmap(isActiveWindow() ?
        "wasabi.titlebar.center.active" : "wasabi.titlebar.center.inactive");
    QPixmap tbTextRight = ms.getBitmap(isActiveWindow() ?
        "wasabi.titlebar.right.active" : "wasabi.titlebar.right.inactive");
    
    if (!tbTextLeft.isNull()) p.drawPixmap(10, 5, tbTextLeft);
    if (!tbTextCenter.isNull()) {
        for (int tx = 20; tx < w - 55; tx += tbTextCenter.width()) {
            int tw = qMin(tbTextCenter.width(), w - 55 - tx);
            p.drawPixmap(tx, 5, tbTextCenter, 0, 0, tw, tbTextCenter.height());
        }
    }
    if (!tbTextRight.isNull()) p.drawPixmap(w - 55, 5, tbTextRight);
    
    // Title text
    p.setPen(QColor(200, 200, 220));
    p.setFont(QFont("Arial", 7, QFont::Bold));
    p.drawText(15, 14, "PLAYLIST EDITOR");
    
    // Close button
    QPixmap closeBg = ms.getBitmap("wasabi.button.bg.title");
    QPixmap closeBtn = ms.getBitmap("wasabi.button.exit");
    if (!closeBg.isNull()) p.drawPixmap(w - 18, 4, closeBg);
    if (!closeBtn.isNull()) p.drawPixmap(w - 17, 4, closeBtn);
    
    // ---- Playlist content area frame ----
    int fy = 18; // below titlebar
    
    // Frame borders from player.pl.* bitmaps
    QPixmap plTL = ms.getBitmap("player.pl.topleft");       // 6x5
    QPixmap plTC = ms.getBitmap("player.pl.topcenter");     // 10x5
    QPixmap plTR = ms.getBitmap("player.pl.topright");      // 6x5
    QPixmap plL = ms.getBitmap("player.pl.left");           // 6x5
    QPixmap plR = ms.getBitmap("player.pl.right");          // 6x5
    QPixmap plBL = ms.getBitmap("player.pl.bottomleft");    // 20x67
    QPixmap plBR = ms.getBitmap("player.pl.bottomright");   // 20x67
    QPixmap plBC = ms.getBitmap("player.pl.bottomcenter");  // 10x25
    
    // Top border
    if (!plTL.isNull()) p.drawPixmap(0, fy, plTL);
    if (!plTC.isNull()) {
        for (int tx = 6; tx < w - 6; tx += plTC.width()) {
            int tw = qMin(plTC.width(), w - 6 - tx);
            p.drawPixmap(tx, fy, plTC, 0, 0, tw, plTC.height());
        }
    }
    if (!plTR.isNull()) p.drawPixmap(w - 6, fy, plTR);
    
    // Side borders
    int borderTop = fy + 5;
    int borderBottom = h - 67; // bottom corners are 67px tall
    for (int by = borderTop; by < borderBottom; by += 5) {
        int bh = qMin(5, borderBottom - by);
        if (!plL.isNull()) p.drawPixmap(0, by, plL, 0, 0, 6, bh);
        if (!plR.isNull()) p.drawPixmap(w - 6, by, plR, 0, 0, 6, bh);
    }
    
    // Body fill
    p.fillRect(6, borderTop, w - 12, borderBottom - borderTop, QColor(27, 28, 40));
    
    // Bottom corners and center
    if (!plBL.isNull()) p.drawPixmap(0, h - 67, plBL);
    if (!plBR.isNull()) p.drawPixmap(w - 20, h - 67, plBR);
    if (!plBC.isNull()) {
        for (int tx = 20; tx < w - 20; tx += plBC.width()) {
            int tw = qMin(plBC.width(), w - 20 - tx);
            p.drawPixmap(tx, h - 25, plBC, 0, 0, tw, plBC.height());
        }
    }
    // Fill area between bottom corners above bottom center strip
    p.fillRect(20, h - 67, w - 40, 42, QColor(27, 28, 40));
    
    // ---- Bottom buttons ----
    int btnY = h - 23;
    
    // Button backgrounds and images
    auto drawPlBtn = [&](const QString &bgId, const QString &btnId, int bx, int by) {
        QPixmap bg = ms.getBitmap(bgId);
        QPixmap btn = ms.getBitmap(btnId);
        if (!bg.isNull()) p.drawPixmap(bx, by, bg);
        if (!btn.isNull()) p.drawPixmap(bx + 3, by + 4, btn);
    };
    
    drawPlBtn("player.pl.button.add.bg", "player.pl.button.add", 5, btnY);
    drawPlBtn("player.pl.button.rem.bg", "player.pl.button.rem", 48, btnY);
    drawPlBtn("player.pl.button.sel.bg", "player.pl.button.sel", 93, btnY);
    drawPlBtn("player.pl.button.misc.bg", "player.pl.button.misc", 132, btnY);
    
    // List button (right-aligned)
    QPixmap listBg = ms.getBitmap("player.pl.button.list.bg");
    QPixmap listBtn = ms.getBitmap("player.pl.button.list");
    if (!listBg.isNull()) p.drawPixmap(w - 115, btnY, listBg);
    if (!listBtn.isNull()) p.drawPixmap(w - 112, btnY + 4, listBtn);
    
    // Time display
    QPixmap timeBg = ms.getBitmap("player.pl.time");
    if (!timeBg.isNull()) p.drawPixmap(w - 62, btnY - 2, timeBg);
    
    // Total time text
    if (!totalTimeStr.isEmpty()) {
        ms.drawBitmapText(p, "player.pe.time.font", totalTimeStr.toUpper(),
                         w - 55, btnY + 5, 55);
    }
    
    // Resizer
    QPixmap resizer = ms.getBitmap("player.pl.resizer");
    if (!resizer.isNull()) p.drawPixmap(w - 24, btnY + 4, resizer);
}

void PlaylistWindow::drawText(QPainter &painter, const QString &text, int x, int y) {
    int currentX = x;
    for (QChar ch : text) {
        QPoint pos = getTextCharPos(ch);
        if (pos.x() != -1) {
            painter.drawPixmap(currentX, y, WinampBitmaps::instance().text, pos.x(), pos.y(), 5, 6);
        }
        currentX += 5;
    }
}

QPoint PlaylistWindow::getTextCharPos(QChar ch) {
    return ::getTextCharPos(ch);
}

void PlaylistListWidget::mousePressEvent(QMouseEvent *event) {
    PlaylistWindow *pl = qobject_cast<PlaylistWindow *>(parentWidget());
    easyArm = false;
    if (event->button() == Qt::LeftButton && pl && pl->mainWindow && pl->mainWindow->easyMoveEnabled()) {
        easyArm = true;
        armGlobal = waMouseGlobalPos(event);
    }
    QListWidget::mousePressEvent(event);
}

void PlaylistListWidget::mouseMoveEvent(QMouseEvent *event) {
    PlaylistWindow *pl = qobject_cast<PlaylistWindow *>(parentWidget());
    if (easyArm && pl && (waMouseGlobalPos(event) - armGlobal).manhattanLength() > 4) {
        easyArm = false;
        listDragging = true;
        pl->beginWindowDrag(armGlobal);
    }
    if (listDragging && pl) {
        pl->continueWindowDrag(waMouseGlobalPos(event));
        return;
    }
    QListWidget::mouseMoveEvent(event);
}

void PlaylistListWidget::mouseReleaseEvent(QMouseEvent *event) {
    if (listDragging) {
        if (PlaylistWindow *pl = qobject_cast<PlaylistWindow *>(parentWidget()))
            pl->endWindowDrag();
        listDragging = false;
        easyArm = false;
        event->accept();
        return;
    }
    easyArm = false;
    QListWidget::mouseReleaseEvent(event);
}

void PlaylistWindow::beginWindowDrag(const QPoint &globalPos) {
    isDragging = !waSystemMove(this);
    dragPosition = globalPos - frameGeometry().topLeft();
}

void PlaylistWindow::continueWindowDrag(const QPoint &globalPos) {
    if (!isDragging)
        return;
    move(globalPos - dragPosition);
    checkSnap();
}

void PlaylistWindow::endWindowDrag() {
    isDragging = false;
}

void PlaylistWindow::mousePressEvent(QMouseEvent *event) {
    int x = event->pos().x();
    int y = event->pos().y();
    int h = height();

    // Shade bar: unshade (w-20) and close (w-11) buttons, drag anywhere else
    if (shadeMode) {
        if (event->button() == Qt::RightButton) {
            showContextMenu(waMouseGlobalPos(event));
        } else if (x >= width() - 20 && x < width() - 11) {
            toggleShadeMode();
        } else if (x >= width() - 11 && x < width() - 2) {
            hide();
            if (mainWindow)
                mainWindow->notePlaylistClosed();
        } else {
            isDragging = !waSystemMove(this);
            dragPosition = waMouseGlobalPos(event) - frameGeometry().topLeft();
        }
        event->accept();
        return;
    }

    // Right-click on playlist items shows context menu
    if (event->button() == Qt::RightButton) {
        // Bottom buttons still respond to right click (matching drawn button positions)
        if (y >= h - 30 && y < h - 12) {
            if (x >= 14 && x < 36) { showAddMenu(waMouseGlobalPos(event)); return; }
            if (x >= 43 && x < 65) { showRemMenu(waMouseGlobalPos(event)); return; }
            if (x >= 72 && x < 94) { showSelMenu(waMouseGlobalPos(event)); return; }
            if (x >= 101 && x < 123) { showMiscMenu(waMouseGlobalPos(event)); return; }
            if (x >= width() - 44 && x < width() - 22) { showListMenu(waMouseGlobalPos(event)); return; }
        }
        // Right-click on list area shows the full context menu
        if (y >= 20 && y < h - 38) {
            showContextMenu(waMouseGlobalPos(event));
            event->accept();
            return;
        }
        return;
    }

    // Left-click bottom buttons (matching drawn positions from draw_pe.cpp)
    if (y >= h - 30 && y < h - 12) {
        if (x >= 14 && x < 36) {
            showAddMenu(waMouseGlobalPos(event));
            event->accept();
            return;
        } else if (x >= 43 && x < 65) {
            showRemMenu(waMouseGlobalPos(event));
            event->accept();
            return;
        } else if (x >= 72 && x < 94) {
            showSelMenu(waMouseGlobalPos(event));
            event->accept();
            return;
        } else if (x >= 101 && x < 123) {
            showMiscMenu(waMouseGlobalPos(event));
            event->accept();
            return;
        } else if (x >= width() - 44 && x < width() - 22) {
            showListMenu(waMouseGlobalPos(event));
            event->accept();
            return;
        }
    }

    if (event->button() == Qt::LeftButton) {
        // Close button: (w-11, 3) 9x9
        if (x >= width() - 11 && x < width() - 2 && y >= 3 && y < 12) {
            hide();
            event->accept();
            return;
        }
        // Windowshade button: (w-20, 3) 9x9
        if (x >= width() - 20 && x < width() - 11 && y >= 3 && y < 12) {
            toggleShadeMode();
            event->accept();
            return;
        }
        
        // Scrollbar drag: x=[width-15, width-7], y=[20, height-38]
        int scrollX = width() - 15;
        int bodyTop = 20;
        int bodyBottom = height() - 38;
        if (x >= scrollX && x < scrollX + 8 && y >= bodyTop && y < bodyBottom) {
            isDraggingScrollbar = true;
            // Calculate scroll position from mouse Y
            if (listWidget && listWidget->count() > 0) {
                QScrollBar *vsb = listWidget->verticalScrollBar();
                if (vsb && vsb->maximum() > 0) {
                    int trackH = bodyBottom - bodyTop;
                    int thumbH = 18;
                    int thumbRange = trackH - thumbH;
                    int clickY = y - bodyTop;
                    int scrollValue = (clickY * vsb->maximum()) / thumbRange;
                    vsb->setValue(qBound(0, scrollValue, vsb->maximum()));
                    update();
                }
            }
            event->accept();
            return;
        }
        
        // Check for resize edges
        if (!shadeMode) {
            ResizeEdge edge = hitTestResize(event->pos());
            if (edge != NoEdge) {
                isResizing = true;
                resizeEdge = edge;
                resizeStartPos = waMouseGlobalPos(event);
                resizeStartSize = size();
                event->accept();
                return;
            }
        }
        isDragging = !waSystemMove(this);
        dragPosition = waMouseGlobalPos(event) - frameGeometry().topLeft();
        event->accept();
    }
}

void PlaylistWindow::dropEvent(QDropEvent *event) {
    const QMimeData *mimeData = event->mimeData();
    if (mimeData->hasUrls()) {
        for (const QUrl &url : mimeData->urls()) {
            QString filePath = url.toLocalFile();
            if (!filePath.isEmpty()) {
                QFileInfo fi(filePath);
                if (fi.isDir()) {
                    addFolderAsync(filePath);
                } else {
                    addTrack(filePath);
                }
            }
        }
        event->acceptProposedAction();
    }
}

void PlaylistWindow::mouseMoveEvent(QMouseEvent *event) {
    // Handle resizing
    if (isResizing) {
        QPoint delta = waMouseGlobalPos(event) - resizeStartPos;
        QSize newSize = resizeStartSize;
        if (resizeEdge & RightEdge)
            newSize.setWidth(qMax(275, resizeStartSize.width() + delta.x()));
        if (resizeEdge & BottomEdge)
            newSize.setHeight(qMax(116, resizeStartSize.height() + delta.y()));
        resize(newSize);
        return;
    }
    
    // Handle scrollbar dragging
    if (isDraggingScrollbar) {
        int y = waMousePos(event).y();
        int bodyTop = 20;
        int bodyBottom = height() - 38;
        if (listWidget && listWidget->count() > 0) {
            QScrollBar *vsb = listWidget->verticalScrollBar();
            if (vsb && vsb->maximum() > 0) {
                int trackH = bodyBottom - bodyTop;
                int thumbH = 18;
                int thumbRange = trackH - thumbH;
                int dragY = y - bodyTop;
                int scrollValue = (dragY * vsb->maximum()) / thumbRange;
                vsb->setValue(qBound(0, scrollValue, vsb->maximum()));
                update();
            }
        }
        return;
    }
    
    // Update cursor for resize edges
    if (!isDragging && !shadeMode) {
        ResizeEdge edge = hitTestResize(event->pos());
        if (edge == BottomRight)
            setCursor(Qt::SizeFDiagCursor);
        else if (edge == RightEdge)
            setCursor(Qt::SizeHorCursor);
        else if (edge == BottomEdge)
            setCursor(Qt::SizeVerCursor);
        else
            setCursor(Qt::ArrowCursor);
    }
    
    if (isDragging) {
        move(waMouseGlobalPos(event) - dragPosition);
        checkSnap();
    }
}

void PlaylistWindow::mouseReleaseEvent(QMouseEvent *event) {
    Q_UNUSED(event);
    isDragging = false;
    isResizing = false;
    isDraggingScrollbar = false;
    resizeEdge = NoEdge;
}

void PlaylistWindow::mouseDoubleClickEvent(QMouseEvent *event) {
    // Double-click on titlebar (not its shade/close buttons) toggles shade mode
    if (event->pos().y() < 20 && event->pos().x() < width() - 20) {
        toggleShadeMode();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void PlaylistWindow::dragEnterEvent(QDragEnterEvent *event) {
    // Ignore drags out of our own list (those carry file URLs too) so reordering can't duplicate.
    if (event->mimeData()->hasUrls() && event->source() != listWidget)
        event->acceptProposedAction();
}

void PlaylistWindow::saveSettings(QSettings &s) {
    s.beginGroup("Playlist");
    s.setValue("x", x());
    s.setValue("y", y());
    s.setValue("snapMode", snapMode);
    s.setValue("width", width());
    s.setValue("height", height());
    // Save track list as a proper string list
    s.setValue("trackList", QVariant(tracks));
    QStringList cueStart, cueEnd, cueTitle;
    for (const CueSpan &span : trackSpans) {
        cueStart << QString::number(span.startMs);
        cueEnd << QString::number(span.endMs);
        cueTitle << span.title;
    }
    s.setValue("cueStart", cueStart);
    s.setValue("cueEnd", cueEnd);
    s.setValue("cueTitle", cueTitle);
    s.setValue("useCustomFont", useCustomPlaylistFont);
    s.setValue("fontFamily", playlistFontFamily);
    s.setValue("fontSize", playlistFontSize);
    s.setValue("recycleBin", playlistRecycleBinEnabled);
    s.setValue("showTrackNumbers", showTrackNumbersInPlaylist);
    s.endGroup();
}

void PlaylistWindow::loadSettings(QSettings &s) {
    s.beginGroup("Playlist");
    if (s.contains("x")) {
        QPoint p(s.value("x").toInt(), s.value("y").toInt());
            if (QGuiApplication::screenAt(p)) move(p);  // skip off-screen (e.g. saved under Wayland)
    }
    if (s.contains("width") && s.contains("height")) {
        int w = qMax(minimumWidth(), s.value("width").toInt());
        int h = qMax(minimumHeight(), s.value("height").toInt());
        resize(w, h);
    }
    snapMode = s.value("snapMode", 0).toInt();
    isSnappedToMain = (snapMode != 0);
    useCustomPlaylistFont = s.value("useCustomFont", false).toBool();
    playlistFontFamily = s.value("fontFamily", playlistFontFamily).toString();
    playlistFontSize = s.value("fontSize", playlistFontSize).toInt();
    playlistRecycleBinEnabled = s.value("recycleBin", false).toBool();
    showTrackNumbersInPlaylist = s.value("showTrackNumbers", true).toBool();
    applyPlaylistColors();

    // Restore tracks — try new format first, then legacy comma-separated
    QStringList savedTracks;
    if (s.contains("trackList")) {
        savedTracks = s.value("trackList").toStringList();
    } else if (s.contains("tracks")) {
        // Legacy format: comma-separated
        QString raw = s.value("tracks").toString();
        savedTracks = raw.split(", ", Qt::SkipEmptyParts);
    }
    const QStringList cueStart = s.value("cueStart").toStringList();
    const QStringList cueEnd = s.value("cueEnd").toStringList();
    const QStringList cueTitle = s.value("cueTitle").toStringList();
    s.endGroup();

    // addTrack queues a duration probe for local files. Restoring through it
    // is what fills lengths after a restart; appending by hand left every
    // saved row at 0:00 until the track was played. Cue spans are applied
    // before the probe timer runs, so a bounded row keeps end-start.
    for (int n = 0; n < savedTracks.size(); ++n) {
        const int before = tracks.size();
        addTrack(savedTracks[n].trimmed());
        if (tracks.size() != before + 1 || n >= cueStart.size() || n >= cueEnd.size())
            continue;
        CueSpan span;
        span.startMs = cueStart[n].toLongLong();
        span.endMs = cueEnd[n].toLongLong();
        if (n < cueTitle.size())
            span.title = cueTitle[n];
        trackSpans.last() = span;
        if (span.endMs >= 0 && !trackDurations.isEmpty())
            trackDurations.last() = qMax(qint64(0), span.endMs - span.startMs);
        if (!span.title.isEmpty() && listWidget->item(tracks.size() - 1))
            listWidget->item(tracks.size() - 1)->setText(trackDisplayName(tracks.size() - 1, tracks.last()));
    }
}

// Right-click context menu on playlist items (matches Windows Winamp)
void PlaylistWindow::showContextMenu(QPoint globalPos) {
    const char *menuStyle = kWinampMenuStyle;

    QMenu menu;
    menu.setStyleSheet(menuStyle);

    bool hasSelection = !listWidget->selectedItems().isEmpty();

    QAction *playAct = menu.addAction("Play item(s)");
    playAct->setShortcut(QKeySequence(Qt::Key_Return));
    playAct->setEnabled(hasSelection);
    menu.addSeparator();
    menu.setToolTipsVisible(true);
    QAction *playCdAct = menu.addAction("Play Audio CD");
    QAction *playDvdAct = menu.addAction("Play DVD");
    QAction *playBrAct = menu.addAction("Play Blu-ray");
    configureDiscMenuAction(playCdAct, DiscKind::AudioCd);
    configureDiscMenuAction(playDvdAct, DiscKind::Dvd);
    configureDiscMenuAction(playBrAct, DiscKind::BluRay);
    menu.addSeparator();

    QAction *removeAct = menu.addAction("Remove item(s)");
    removeAct->setShortcut(QKeySequence(Qt::Key_Delete));
    removeAct->setEnabled(hasSelection);
    QAction *cropAct = menu.addAction("Crop files");
    cropAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Delete));
    cropAct->setEnabled(hasSelection);
    QAction *restoreAct = nullptr;
    if (playlistRecycleBinEnabled) {
        restoreAct = menu.addAction("Restore Last Removed Item");
        restoreAct->setEnabled(!removedTracksStack.isEmpty());
    }
    menu.addSeparator();

    QAction *fileInfoAct = menu.addAction("View file info...");
    fileInfoAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_3));
    fileInfoAct->setEnabled(hasSelection);
    QAction *editEntryAct = menu.addAction("Playlist entry...");
    editEntryAct->setEnabled(hasSelection);
    menu.addSeparator();

    // Sort submenu
    QMenu *sortMenu = menu.addMenu("Sort");
    sortMenu->setStyleSheet(menuStyle);
    QAction *sortTitleAct = sortMenu->addAction("Sort list by title");
    sortTitleAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_1));
    QAction *sortFilenameAct = sortMenu->addAction("Sort list by filename");
    sortFilenameAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_2));
    QAction *sortPathAct = sortMenu->addAction("Sort list by path + filename");
    sortPathAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_3));
    sortMenu->addSeparator();
    QAction *reverseAct = sortMenu->addAction("Reverse list");
    reverseAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_R));
    QAction *randomizeAct = sortMenu->addAction("Randomize list");
    randomizeAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));

    menu.addSeparator();

    QAction *exploreAct = menu.addAction("Explore item folder");
    exploreAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F));
    exploreAct->setEnabled(hasSelection);

    QAction *moveUpAct = menu.addAction("Move up");
    moveUpAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Up));
    moveUpAct->setEnabled(hasSelection);
    QAction *moveDownAct = menu.addAction("Move down");
    moveDownAct->setShortcut(QKeySequence(Qt::ALT | Qt::Key_Down));
    moveDownAct->setEnabled(hasSelection);

    menu.addSeparator();

    QAction *selAllAct = menu.addAction("Select all");
    selAllAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_A));
    QAction *selNoneAct = menu.addAction("Select none");
    QAction *selInvAct = menu.addAction("Invert selection");
    selInvAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_I));

    QAction *sel = menu.exec(globalPos);
    if (!sel) return;

    if (sel == playAct) {
        int row = listWidget->currentRow();
        if (row >= 0 && row < tracks.size())
            emit trackDoubleClicked(tracks[row]);
    }
    else if (sel == playCdAct && mainWindow) mainWindow->playAudioCd();
    else if (sel == playDvdAct && mainWindow) mainWindow->playDvd();
    else if (sel == playBrAct && mainWindow) mainWindow->playBluRay();
    else if (sel == removeAct) removeSelected();
    else if (sel == cropAct) cropSelected();
    else if (restoreAct && sel == restoreAct) restoreLastRemoved();
    else if (sel == fileInfoAct) {
        int row = listWidget->currentRow();
        if (row >= 0 && row < tracks.size()) {
            auto *dlg = new FileInfoDialog(tracks[row], nullptr, this);
            dlg->setAttribute(Qt::WA_DeleteOnClose);
            connect(dlg, &FileInfoDialog::tagsSaved, this, [this](const QString &) {
                rebuildListDisplay();
            });
            dlg->exec();
        }
    }
    else if (sel == editEntryAct) {
        int row = listWidget->currentRow();
        if (row >= 0 && row < tracks.size()) {
            bool ok;
            QString newPath = QInputDialog::getText(this, "Edit Playlist Entry",
                "File path:", QLineEdit::Normal, tracks[row], &ok);
            if (ok && !newPath.isEmpty()) {
                tracks[row] = newPath;
                rebuildListDisplay();
            }
        }
    }
    else if (sel == sortTitleAct) sortByTitle();
    else if (sel == sortFilenameAct) sortByFilename();
    else if (sel == sortPathAct) sortByPath();
    else if (sel == reverseAct) reverseList();
    else if (sel == randomizeAct) randomizeList();
    else if (sel == exploreAct) exploreFolderOfSelected();
    else if (sel == moveUpAct) moveSelectedUp();
    else if (sel == moveDownAct) moveSelectedDown();
    else if (sel == selAllAct) listWidget->selectAll();
    else if (sel == selNoneAct) listWidget->clearSelection();
    else if (sel == selInvAct) {
        for (int i = 0; i < listWidget->count(); i++)
            listWidget->item(i)->setSelected(!listWidget->item(i)->isSelected());
    }
}

void PlaylistWindow::showAddMenu(QPoint globalPos) {
    QMenu menu;
    menu.setStyleSheet(kWinampMenuStyle);
    
    QAction *addFiles = menu.addAction("Add file(s)\tL");
    QAction *addDir = menu.addAction("Add folder\tShift+L");
    QAction *addUrl = menu.addAction("Add URL\tCtrl+L");
    
    QAction *selected = menu.exec(globalPos);
    if (selected == addFiles) {
        QStringList files = QFileDialog::getOpenFileNames(this, "Add Files", QString(), 
            kAudioFileFilter);
        for (const QString &file : files) {
            if (!file.isEmpty()) {
                addTrack(file);
            }
        }
    } else if (selected == addDir) {
        QString dir = QFileDialog::getExistingDirectory(this, "Add Directory");
        if (!dir.isEmpty()) {
            addFolderAsync(dir);
        }
    } else if (selected == addUrl) {
        bool ok;
        QString url = QInputDialog::getText(this, "Add URL",
            "Enter URL:", QLineEdit::Normal, "http://", &ok);
        if (ok && !url.isEmpty()) {
            addTrack(url);
        }
    }
}

void PlaylistWindow::showRemMenu(QPoint globalPos) {
    QMenu menu;
    menu.setStyleSheet(kWinampMenuStyle);
    
    QAction *removeSel = menu.addAction("Remove selected\tDel");
    QAction *crop = menu.addAction("Crop selected\tCtrl+Del");
    QAction *clear = menu.addAction("Clear playlist\tCtrl+Shift+Del");
    menu.addSeparator();
    QAction *removeDead = menu.addAction("Remove missing files\tAlt+Del");
    QAction *removeDupes = menu.addAction("Remove duplicates");
    
    QAction *selected = menu.exec(globalPos);
    if (selected == removeSel) removeSelected();
    else if (selected == crop) cropSelected();
    else if (selected == clear) clearPlaylist();
    else if (selected == removeDead) removeDeadFiles();
    else if (selected == removeDupes) {
        // Remove duplicate entries (keep first occurrence)
        QSet<QString> seen;
        for (int i = tracks.size() - 1; i >= 0; i--) {
            if (seen.contains(tracks[i])) {
                tracks.removeAt(i);
                if (i < trackDurations.size()) trackDurations.removeAt(i);
            } else {
                seen.insert(tracks[i]);
            }
        }
        rebuildListDisplay();
        updateTotalTimeDisplay();
    }
}

void PlaylistWindow::showSelMenu(QPoint globalPos) {
    QMenu menu;
    menu.setStyleSheet(kWinampMenuStyle);
    
    QAction *selectAll = menu.addAction("Select all\tCtrl+A");
    QAction *selectNone = menu.addAction("Select none");
    QAction *invertSel = menu.addAction("Invert selection\tCtrl+I");
    
    QAction *selected = menu.exec(globalPos);
    if (selected == selectAll) {
        listWidget->selectAll();
    } else if (selected == selectNone) {
        listWidget->clearSelection();
    } else if (selected == invertSel) {
        for (int i = 0; i < listWidget->count(); i++)
            listWidget->item(i)->setSelected(!listWidget->item(i)->isSelected());
    }
}

void PlaylistWindow::showMiscMenu(QPoint globalPos) {
    const char *menuStyle = kWinampMenuStyle;

    QMenu menu;
    menu.setStyleSheet(menuStyle);

    // File Info submenu (matches Windows MISC → File info)
    QMenu *fileInfoMenu = menu.addMenu("File info");
    fileInfoMenu->setStyleSheet(menuStyle);
    QAction *fileInfoAct = fileInfoMenu->addAction("View file info...\tAlt+3");
    QAction *editEntryAct = fileInfoMenu->addAction("Playlist entry...\tCtrl+E");

    // Sort submenu (matches Windows MISC → Sort)
    QMenu *sortMenu = menu.addMenu("Sort");
    sortMenu->setStyleSheet(menuStyle);
    QAction *sortTitleAct = sortMenu->addAction("Sort list by title\tCtrl+Shift+1");
    QAction *sortFilenameAct = sortMenu->addAction("Sort list by filename\tCtrl+Shift+2");
    QAction *sortPathAct = sortMenu->addAction("Sort list by path + filename\tCtrl+Shift+3");
    sortMenu->addSeparator();
    QAction *reverseAct = sortMenu->addAction("Reverse list\tCtrl+R");
    QAction *randomizeAct = sortMenu->addAction("Randomize list\tCtrl+Shift+R");

    // Misc submenu (matches Windows MISC → Misc)
    QMenu *miscMenu = menu.addMenu("Misc");
    miscMenu->setStyleSheet(menuStyle);
    QAction *htmlAct = miscMenu->addAction("Generate HTML playlist...\tCtrl+Alt+G");
    miscMenu->addSeparator();
    QAction *moveUpAct = miscMenu->addAction("Move selected up\tAlt+Up");
    QAction *moveDownAct = miscMenu->addAction("Move selected down\tAlt+Down");
    miscMenu->addSeparator();
    QAction *exploreAct = miscMenu->addAction("Explore item folder\tCtrl+F");

    QAction *selected = menu.exec(globalPos);
    if (!selected) return;

    if (selected == fileInfoAct) {
        int row = listWidget->currentRow();
        if (row >= 0 && row < tracks.size()) {
            auto *dlg = new FileInfoDialog(tracks[row], nullptr, this);
            dlg->setAttribute(Qt::WA_DeleteOnClose);
            connect(dlg, &FileInfoDialog::tagsSaved, this, [this](const QString &) {
                rebuildListDisplay();
            });
            dlg->exec();
        }
    }
    else if (selected == editEntryAct) {
        int row = listWidget->currentRow();
        if (row >= 0 && row < tracks.size()) {
            bool ok;
            QString newPath = QInputDialog::getText(this, "Edit Playlist Entry",
                "File path:", QLineEdit::Normal, tracks[row], &ok);
            if (ok && !newPath.isEmpty()) {
                tracks[row] = newPath;
                rebuildListDisplay();
            }
        }
    }
    else if (selected == sortTitleAct) sortByTitle();
    else if (selected == sortFilenameAct) sortByFilename();
    else if (selected == sortPathAct) sortByPath();
    else if (selected == reverseAct) this->reverseList();
    else if (selected == randomizeAct) this->randomizeList();
    else if (selected == htmlAct) generateHtmlPlaylist();
    else if (selected == moveUpAct) moveSelectedUp();
    else if (selected == moveDownAct) moveSelectedDown();
    else if (selected == exploreAct) exploreFolderOfSelected();
}

void PlaylistWindow::showListMenu(QPoint globalPos) {
    QMenu menu;
    menu.setStyleSheet(kWinampMenuStyle);

    menu.setToolTipsVisible(true);
    QAction *playCdAct = menu.addAction("Play Audio CD");
    QAction *playDvdAct = menu.addAction("Play DVD");
    QAction *playBrAct = menu.addAction("Play Blu-ray");
    configureDiscMenuAction(playCdAct, DiscKind::AudioCd);
    configureDiscMenuAction(playDvdAct, DiscKind::Dvd);
    configureDiscMenuAction(playBrAct, DiscKind::BluRay);
    menu.addSeparator();
    QAction *newPl = menu.addAction("New playlist\tCtrl+N");
    QAction *openPl = menu.addAction("Open playlist...\tCtrl+O");
    QAction *savePl = menu.addAction("Save playlist...\tCtrl+S");
    menu.addSeparator();
    QAction *genPl = menu.addAction("Generate playlist...");

    QAction *selected = menu.exec(globalPos);
    if (selected == playCdAct && mainWindow) mainWindow->playAudioCd();
    else if (selected == playDvdAct && mainWindow) mainWindow->playDvd();
    else if (selected == playBrAct && mainWindow) mainWindow->playBluRay();
    else if (selected == newPl) {
        clearPlaylist();
    } else if (selected == openPl) {
        QString fileName = QFileDialog::getOpenFileName(this, "Open Playlist", "",
            "Playlist Files (*.m3u *.m3u8 *.pls);;All Files (*)");
        if (!fileName.isEmpty()) {
            clearPlaylist();
            QFile file(fileName);
            if (file.open(QIODevice::ReadOnly)) {
                const QUrl base = QUrl::fromLocalFile(QFileInfo(fileName).absolutePath() + QLatin1Char('/'));
                addPlaylistText(file.readAll(), base);
                file.close();
            }
        }
    } else if (selected == savePl) {
        QString fileName = QFileDialog::getSaveFileName(this, "Save Playlist", "",
            "M3U Playlist (*.m3u);;M3U8 Playlist (*.m3u8);;All Files (*)");
        if (!fileName.isEmpty()) {
            QFile file(fileName);
            if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                QTextStream out(&file);
                out << "#EXTM3U\n";
                for (int i = 0; i < tracks.size(); i++) {
                    qint64 durSec = (i < trackDurations.size()) ? trackDurations[i] / 1000 : -1;
                        QString title = playlistEntryLabel(tracks[i]);
                    out << "#EXTINF:" << durSec << "," << title << "\n";
                    out << tracks[i] << "\n";
                }
                file.close();
            } else {
                QMessageBox::warning(this, "Save Playlist", "Could not save playlist:\n" + file.errorString());
            }
        }
    } else if (selected == genPl) {
        // Show playlist generator dialog
        QDialog dialog(this);
        dialog.setWindowTitle(TR("win.plgen.title", "Playlist Generator"));
        dialog.setModal(true);
        dialog.resize(350, 200);
        dialog.setStyleSheet(
            "QDialog { background-color: #2b2d3d; color: #00ff00; }"
            "QLabel { color: #00ff00; }"
            "QPushButton { background-color: #1a1c2a; color: #00ff00; border: 1px solid #555; padding: 5px 15px; }"
            "QPushButton:hover { background-color: #0000c6; }"
            "QSpinBox { background-color: #1a1c2a; color: #00ff00; border: 1px solid #555; }"
            "QCheckBox { color: #00ff00; }"
        );
        
        QVBoxLayout *layout = new QVBoxLayout(&dialog);
        
        // Number of tracks
        QHBoxLayout *countLayout = new QHBoxLayout();
        QLabel *countLabel = new QLabel(TR("plgen.numtracks", "Number of tracks:"));
        QSpinBox *countSpin = new QSpinBox();
        countSpin->setMinimum(1);
        countSpin->setMaximum(1000);
        countSpin->setValue(50);
        countLayout->addWidget(countLabel);
        countLayout->addWidget(countSpin);
        countLayout->addStretch();
        layout->addLayout(countLayout);
        
        // Replace or add option
        QCheckBox *replaceCheck = new QCheckBox(TR("plgen.replace", "Replace current playlist (otherwise add to current)"));
        replaceCheck->setChecked(false);
        layout->addWidget(replaceCheck);
        
        layout->addStretch();
        
        // Buttons
        QHBoxLayout *buttonLayout = new QHBoxLayout();
        buttonLayout->addStretch();
        QPushButton *okBtn = new QPushButton(TR("button.generate", "Generate"));
        QPushButton *cancelBtn = new QPushButton(TR("button.cancel", "Cancel"));
        buttonLayout->addWidget(okBtn);
        buttonLayout->addWidget(cancelBtn);
        layout->addLayout(buttonLayout);
        
        connect(okBtn, &QPushButton::clicked, &dialog, &QDialog::accept);
        connect(cancelBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
        
        if (dialog.exec() == QDialog::Accepted) {
            int numTracks = countSpin->value();
            bool replace = replaceCheck->isChecked();
            
            if (replace) {
                clearPlaylist();
            }
            
            // Scan music directory for all audio files
            QStringList allFiles;
            QString musicPath = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
            if (musicPath.isEmpty() || !QDir(musicPath).exists()) {
                musicPath = QDir::homePath();
            }
            
            QStringList queue;
            queue << musicPath;
            QStringList filters;
            filters << "*.mp3" << "*.flac" << "*.ogg" << "*.wav" << "*.m4a" 
                   << "*.aac" << "*.wma" << "*.opus";
            
            while (!queue.isEmpty() && allFiles.size() < numTracks * 10) {
                QString currentDir = queue.takeFirst();
                QDir dir(currentDir);
                
                // Add audio files
                QFileInfoList files = dir.entryInfoList(filters, QDir::Files);
                for (const QFileInfo &file : files) {
                    allFiles << file.absoluteFilePath();
                }
                
                // Add subdirectories to queue
                QFileInfoList subdirs = dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
                for (const QFileInfo &subdir : subdirs) {
                    queue << subdir.absoluteFilePath();
                }
            }
            
            if (allFiles.isEmpty()) {
                QMessageBox::information(this, "Playlist Generator", 
                    "No audio files found in " + musicPath);
                return;
            }
            
            // Randomly select tracks
            std::random_device rd;
            std::mt19937 g(rd());
            std::shuffle(allFiles.begin(), allFiles.end(), g);
            
            int tracksToAdd = qMin(numTracks, allFiles.size());
            for (int i = 0; i < tracksToAdd; i++) {
                addTrack(allFiles[i]);
            }
        }
    }
}


void PlaylistWindow::dockRightOfMain() {
    if (!mainWindow || !waCanPositionWindows()) return;
    move(mainWindow->pos().x() + mainWindow->width(), mainWindow->pos().y());
    snapMode = 1;
    snapOffsetY = 0;
    isSnappedToMain = true;
}

void PlaylistWindow::checkSnap() {
    if (!mainWindow || !waCanPositionWindows()) {
        isSnappedToMain = false;
        snapMode = 0;
        return;
    }
    if (!g_snapWindowsEnabled) {
        isSnappedToMain = false;
        snapMode = 0;
        return;
    }

    const int snapDist = g_snapDistance;
    const QPoint mainPos = mainWindow->pos();
    const QSize mainSize = mainWindow->size();
    const QPoint myPos = pos();
    const QSize mySize = size();

    // Right of main, top-aligned (default stack)
    if (qAbs(myPos.x() - (mainPos.x() + mainSize.width())) <= snapDist &&
        qAbs(myPos.y() - mainPos.y()) <= snapDist) {
        move(mainPos.x() + mainSize.width(), mainPos.y());
        snapMode = 1;
        snapOffsetY = 0;
        isSnappedToMain = true;
        return;
    }
    // Beside the main window, but keep the playlist's own vertical position.
    if (qAbs(myPos.x() - (mainPos.x() + mainSize.width())) <= snapDist &&
        myPos.y() + mySize.height() > mainPos.y() - snapDist &&
        myPos.y() < mainPos.y() + mainSize.height() + snapDist) {
        move(mainPos.x() + mainSize.width(), myPos.y());
        snapMode = 1;
        snapOffsetY = myPos.y() - mainPos.y();
        isSnappedToMain = true;
        return;
    }

    // Below EQ (main + classic EQ height)
    const int eqH = g_isModernSkin ? 113 : 116;
    const int eqBottom = mainPos.y() + mainSize.height() + eqH;
    if (qAbs(myPos.x() - mainPos.x()) <= snapDist &&
        qAbs(myPos.y() - eqBottom) <= snapDist) {
        move(mainPos.x(), eqBottom);
        snapMode = 2;
        isSnappedToMain = true;
        return;
    }

    // Below main directly
    if (qAbs(myPos.x() - mainPos.x()) <= snapDist &&
        qAbs(myPos.y() - (mainPos.y() + mainSize.height())) <= snapDist) {
        move(mainPos.x(), mainPos.y() + mainSize.height());
        snapMode = 3;
        isSnappedToMain = true;
        return;
    }

    // Left of main
    if (qAbs(myPos.x() + mySize.width() - mainPos.x()) <= snapDist &&
        qAbs(myPos.y() - mainPos.y()) <= snapDist) {
        move(mainPos.x() - mySize.width(), mainPos.y());
        snapMode = 4;
        isSnappedToMain = true;
        return;
    }

    snapMode = 0;
    snapOffsetY = 0;
    isSnappedToMain = false;
}

void PlaylistWindow::followMain() {
    if (!mainWindow || !isVisible() || snapMode == 0 || !waCanPositionWindows())
        return;
    const QPoint mainPos = mainWindow->pos();

    switch (snapMode) {
        case 1:  // right of main
            move(mainPos.x() + mainWindow->width(), mainPos.y() + snapOffsetY);
            break;
        case 2:  // below EQ
        {
            const int eqH = g_isModernSkin ? 113 : 116;
            move(mainPos.x(), mainPos.y() + mainWindow->height() + eqH);
            break;
        }
        case 3:  // below main
            move(mainPos.x(), mainPos.y() + mainWindow->height());
            break;
        case 4:  // left of main
            move(mainPos.x() - width(), mainPos.y());
            break;
        default:
            break;
    }
}
