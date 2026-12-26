// media_library.h - Winamp Media Library
#pragma once

#include <QWidget>
#include <QPainter>
#include <QMouseEvent>
#include <QMenu>
#include <QTreeWidget>
#include <QTableWidget>
#include <QSplitter>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QHeaderView>
#include <QFileSystemModel>
#include <QStandardPaths>
#include <QCoreApplication>
#include <QSettings>
#include <QDir>
#include <QHash>
#include <QEvent>
#include "constants.h"
#include "compat.h"
#include "translator.h"

// Winamp GEN.BMP generic window chrome (media library, AVS and other gen windows).
// Sheet layout: two 20px title rows (active at y=0, inactive at y=21), each with six
// 25px pieces: left corner, left end, title centre, right end, side fill, right corner.
// Bottom left (0,42) and bottom right (0,57) corners are 125x14, bottom fill is
// (127,72,25,14). Left border (127,42,11,29), right border (139,42,8,29), with
// 24px bottom pieces at (158,42) and (170,42). Pressed close button (148,42,9,9).
// Title font: active letters at y=88, inactive at y=96, digits at y=72 / y=80.
struct GenChrome {
    static constexpr int titleH = 20;
    static constexpr int leftW = 11;
    static constexpr int rightW = 8;
    static constexpr int bottomH = 14;
    static constexpr int pieceW = 25;
    static constexpr int cornerW = 125;
    static constexpr int sideTileH = 29;
    static constexpr int sideBottomH = 24;
    static constexpr int gripSize = 20;

    static QRect topLeft(bool a) { return QRect(0, a ? 0 : 21, pieceW, titleH); }
    static QRect topLeftEnd(bool a) { return QRect(26, a ? 0 : 21, pieceW, titleH); }
    static QRect topCenter(bool a) { return QRect(52, a ? 0 : 21, pieceW, titleH); }
    static QRect topRightEnd(bool a) { return QRect(78, a ? 0 : 21, pieceW, titleH); }
    static QRect topFill(bool a) { return QRect(104, a ? 0 : 21, pieceW, titleH); }
    static QRect topRight(bool a) { return QRect(130, a ? 0 : 21, pieceW, titleH); }
    static QRect bottomLeft() { return QRect(0, 42, cornerW, bottomH); }
    static QRect bottomRight() { return QRect(0, 57, cornerW, bottomH); }
    static QRect bottomFill() { return QRect(127, 72, pieceW, bottomH); }
    static QRect sideLeft() { return QRect(127, 42, leftW, sideTileH); }
    static QRect sideLeftBottom() { return QRect(158, 42, leftW, sideBottomH); }
    static QRect sideRight() { return QRect(139, 42, rightW, sideTileH); }
    static QRect sideRightBottom() { return QRect(170, 42, rightW, sideBottomH); }
    static QRect closePressed() { return QRect(148, 42, 9, 9); }
};

class MediaLibraryWindow : public QWidget {
    Q_OBJECT
    
public:
    MediaLibraryWindow(QWidget *parent = nullptr) : QWidget(parent) {
        setWindowTitle(TR("win.library.title", "Winamp Library"));
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_DeleteOnClose, false);  // Don't delete on close, just hide
        setMouseTracking(true);
        resize(275, 300);
        setMinimumSize(275, 116);
        
        // Start with the saved skin so the library matches the player on startup
        {
            QSettings s(configPath(), QSettings::IniFormat);
            skinPath = s.value("skin").toString();
        }
        loadSkin();
        
        // Create tree view for browsing music folders
        treeView = new QTreeView(this);
        fileModel = new QFileSystemModel(this);
        
        // Start at user's home music directory or home
        QString musicPath = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        if (musicPath.isEmpty() || !QDir(musicPath).exists()) {
            musicPath = QDir::homePath();
        }
        
        fileModel->setRootPath(musicPath);
        
        // Filter for audio/media files
        QStringList filters = mediaDirectoryFilters();
        fileModel->setNameFilters(filters);
        fileModel->setNameFilterDisables(false); // Hide non-matching files
        
        treeView->setModel(fileModel);
        treeView->setRootIndex(fileModel->index(musicPath));
        treeView->setColumnWidth(0, 200);
        treeView->setSelectionMode(QTreeView::ExtendedSelection);
        applyTreeStyle();
        
        // Double-click to add to playlist
        connect(treeView, &QTreeView::doubleClicked, this, &MediaLibraryWindow::onItemDoubleClicked);
        
        updateLayout();
        
        isDragging = false;
        isResizing = false;
        resizeEdge = NoEdge;
    }
    
    void setPlaylistWindow(QObject *pl) { playlistWindow = pl; }

    // Follow the player's skin. Accepts a skin directory or a .wsz/.zip archive.
    // Falls back to the default skin when the chosen skin has no gen.bmp.
    void setSkinPath(const QString &path) {
        skinPath = path;
        loadSkin();
        applyTreeStyle();
        update();
    }
    
signals:
    void addToPlaylist(const QString &filePath);
    void addToPlaylistRecursive(const QString &dirPath);
    
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        const int w = width();
        const int h = height();

        p.fillRect(rect(), bgColor);

        if (genBitmap.isNull() || genBitmap.width() < 155 || genBitmap.height() < 103) {
            // Fallback if skin not loaded
            p.fillRect(rect(), QColor(36, 36, 60));
            p.setPen(fgColor);
            p.drawText(QRect(0, 0, w, GenChrome::titleH), Qt::AlignCenter, windowTitle());
            return;
        }

        const bool active = isActiveWindow();
        const int titleH = GenChrome::titleH;
        const int leftW = GenChrome::leftW;
        const int rightW = GenChrome::rightW;
        const int bottomH = GenChrome::bottomH;
        const int pieceW = GenChrome::pieceW;

        auto tileH = [&](const QRect &src, int dx, int dy, int dw, int dh) {
            if (dw <= 0 || dh <= 0 || src.width() <= 0) return;
            p.save();
            p.setClipRect(QRect(dx, dy, dw, dh), Qt::IntersectClip);
            for (int x = dx; x < dx + dw; x += src.width())
                p.drawPixmap(x, dy, genBitmap, src.x(), src.y(), src.width(), qMin(src.height(), dh));
            p.restore();
        };
        auto tileV = [&](const QRect &src, int dx, int dy, int dh) {
            if (dh <= 0 || src.height() <= 0) return;
            p.save();
            p.setClipRect(QRect(dx, dy, src.width(), dh), Qt::IntersectClip);
            for (int y = dy; y < dy + dh; y += src.height())
                p.drawPixmap(dx, y, genBitmap, src.x(), src.y(), src.width(), src.height());
            p.restore();
        };
        auto blit = [&](int dx, int dy, const QRect &src) {
            p.drawPixmap(dx, dy, genBitmap, src.x(), src.y(), src.width(), src.height());
        };

        // ---- Title bar: (1) (5..) (2) (3.. title ..3) (4) (5..) (6) ----
        const QString title = windowTitle().toUpper();
        const int textW = titleTextWidth(title);
        const int fixedW = 4 * pieceW;
        int leftFill = 0, rightFill = 0, centerW = textW + 7;
        const int avail = w - fixedW;
        if (avail >= centerW) {
            leftFill = (avail - centerW) / 2;
            rightFill = avail - centerW - leftFill;
        } else {
            centerW = qMax(0, avail);
        }
        int x = 0;
        blit(x, 0, GenChrome::topLeft(active));
        x += pieceW;
        tileH(GenChrome::topFill(active), x, 0, leftFill, titleH);
        x += leftFill;
        if (w >= 2 * pieceW) blit(x, 0, GenChrome::topLeftEnd(active));
        x += pieceW;
        const int centerX = x;
        tileH(GenChrome::topCenter(active), x, 0, centerW, titleH);
        x += centerW;
        if (w >= 3 * pieceW) blit(x, 0, GenChrome::topRightEnd(active));
        x += pieceW;
        tileH(GenChrome::topFill(active), x, 0, rightFill, titleH);
        blit(w - pieceW, 0, GenChrome::topRight(active));

        // Title text, centred in the title centre piece
        if (centerW > 7) {
            p.save();
            p.setClipRect(QRect(centerX + 3, 0, centerW - 6, titleH), Qt::IntersectClip);
            int tx = centerX + (centerW - textW) / 2;
            const int ty = 6;
            for (const QChar &ch : title) {
                const GenGlyph g = glyphFor(ch, active);
                if (g.valid)
                    p.drawPixmap(tx, ty, genBitmap, g.x, g.y, g.w, 7);
                tx += (ch == ' ') ? 5 : (g.valid ? g.w : 5);
            }
            p.restore();
        }

        // Pressed close button (the normal button is part of the right corner piece)
        if (closePressed)
            blit(w - 11, 3, GenChrome::closePressed());

        // ---- Side borders ----
        const int sideTop = titleH;
        const int sideBottom = h - bottomH;
        const int sideH = sideBottom - sideTop;
        if (sideH > 0) {
            tileV(GenChrome::sideLeft(), 0, sideTop, sideH);
            tileV(GenChrome::sideRight(), w - rightW, sideTop, sideH);
            const int bottomPieceH = qMin(GenChrome::sideBottomH, sideH);
            p.drawPixmap(0, sideBottom - bottomPieceH, genBitmap,
                         GenChrome::sideLeftBottom().x(),
                         GenChrome::sideLeftBottom().y() + GenChrome::sideBottomH - bottomPieceH,
                         leftW, bottomPieceH);
            p.drawPixmap(w - rightW, sideBottom - bottomPieceH, genBitmap,
                         GenChrome::sideRightBottom().x(),
                         GenChrome::sideRightBottom().y() + GenChrome::sideBottomH - bottomPieceH,
                         rightW, bottomPieceH);
        }

        // ---- Bottom border with resize grip ----
        const int by = h - bottomH;
        tileH(GenChrome::bottomFill(), 0, by, w, bottomH);
        const int cornerW = qMin(GenChrome::cornerW, w / 2);
        p.drawPixmap(0, by, genBitmap, 0, 42, cornerW, bottomH);
        p.drawPixmap(w - cornerW, by, genBitmap, GenChrome::cornerW - cornerW, 57, cornerW, bottomH);

        // ---- Content area ----
        p.fillRect(leftW, titleH, w - leftW - rightW, h - titleH - bottomH, bgColor);
    }
    
    void resizeEvent(QResizeEvent*) override {
        updateLayout();
    }

    void changeEvent(QEvent *event) override {
        if (event->type() == QEvent::ActivationChange)
            update();
        QWidget::changeEvent(event);
    }
    
    void mousePressEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            const QPoint pos = event->pos();
            if (closeButtonRect().contains(pos)) {
                closePressed = true;
                update();
                return;
            }

            // Resize grip in the bottom-right corner, plus the window edges
            ResizeEdge edge = hitTestResize(pos);
            if (edge != NoEdge) {
                isResizing = true;
                resizeEdge = edge;
                resizeStartPos = waMouseGlobalPos(event);
                resizeStartGeometry = geometry();
                return;
            }
            
            // Titlebar is draggable
            if (pos.y() < GenChrome::titleH) {
                isDragging = !waSystemMove(this);
                dragStartPos = pos;
            }
        }
    }
    
    void mouseMoveEvent(QMouseEvent *event) override {
        if (isResizing) {
            QPoint delta = waMouseGlobalPos(event) - resizeStartPos;
            QRect newGeom = resizeStartGeometry;
            
            if (resizeEdge & LeftEdge) {
                int newX = resizeStartGeometry.x() + delta.x();
                int newWidth = resizeStartGeometry.width() - delta.x();
                if (newWidth >= minimumWidth()) {
                    newGeom.setX(newX);
                    newGeom.setWidth(newWidth);
                }
            }
            if (resizeEdge & RightEdge) {
                newGeom.setWidth(qMax(minimumWidth(), resizeStartGeometry.width() + delta.x()));
            }
            if (resizeEdge & TopEdge) {
                int newY = resizeStartGeometry.y() + delta.y();
                int newHeight = resizeStartGeometry.height() - delta.y();
                if (newHeight >= minimumHeight()) {
                    newGeom.setY(newY);
                    newGeom.setHeight(newHeight);
                }
            }
            if (resizeEdge & BottomEdge) {
                newGeom.setHeight(qMax(minimumHeight(), resizeStartGeometry.height() + delta.y()));
            }
            
            setGeometry(newGeom);
            return;
        }
        
        if (isDragging) {
            move(waMouseGlobalPos(event) - dragStartPos);
            return;
        }

        if (closePressed) {
            if (!closeButtonRect().contains(event->pos())) {
                closePressed = false;
                update();
            }
            return;
        }
        
        // Update cursor for resize edges
        ResizeEdge edge = hitTestResize(event->pos());
        updateCursorForEdge(edge);
    }
    
    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() == Qt::LeftButton) {
            if (closePressed) {
                closePressed = false;
                update();
                if (closeButtonRect().contains(event->pos()))
                    hide();
                return;
            }
            isDragging = false;
            isResizing = false;
            resizeEdge = NoEdge;
        }
    }
    
    void mouseDoubleClickEvent(QMouseEvent *event) override {
        // Double-click titlebar to close
        if (event->pos().y() < GenChrome::titleH && !closeButtonRect().contains(event->pos())) {
            hide();
        }
    }
    
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) {
            hide();
        } else {
            QWidget::keyPressEvent(event);
        }
    }
    
private slots:
    void onItemDoubleClicked(const QModelIndex &index) {
        QString path = fileModel->filePath(index);
        QFileInfo info(path);
        
        if (info.isFile()) {
            // Single file - add to playlist
            emit addToPlaylist(path);
        } else if (info.isDir()) {
            // Directory - add all audio files recursively
            emit addToPlaylistRecursive(path);
        }
    }
    
private:
    enum ResizeEdge {
        NoEdge = 0,
        LeftEdge = 1,
        RightEdge = 2,
        TopEdge = 4,
        BottomEdge = 8
    };

    struct GenGlyph {
        int x = 0;
        int y = 0;
        int w = 0;
        bool valid = false;
    };

    QRect closeButtonRect() const {
        return QRect(width() - 11, 3, 9, 9);
    }

    // Case-insensitive lookup of a file inside a skin directory
    static QString findSkinFile(const QString &dir, const QString &name) {
        if (dir.isEmpty()) return QString();
        QDir d(dir);
        if (!d.exists()) return QString();
        const QString exact = d.filePath(name);
        if (QFile::exists(exact)) return exact;
        const QStringList entries = d.entryList(QDir::Files);
        for (const QString &e : entries) {
            if (e.compare(name, Qt::CaseInsensitive) == 0)
                return d.filePath(e);
        }
        return QString();
    }

    QStringList defaultSkinDirs() const {
        const QString appDir = QCoreApplication::applicationDirPath();
        QStringList dirs = { "skins/default", "assets" };
        dirs << winampSkinAndResourcePaths(appDir);
        return dirs;
    }

    void loadSkin() {
        genBitmap = QPixmap();
        genexBitmap = QPixmap();

        QStringList dirs;
        QString dir = skinPath;
        if (!dir.isEmpty() && isSkinArchivePath(dir))
            dir = QFile::exists(dir) ? extractSkinArchive(dir) : QString();
        if (!dir.isEmpty() && QDir(dir).exists() && !isModernSkinDir(dir))
            dirs << dir;
        dirs << defaultSkinDirs();

        QString genDir;
        for (const QString &d : dirs) {
            const QString gen = findSkinFile(d, "gen.bmp");
            if (!gen.isEmpty()) {
                QPixmap pm(gen);
                if (!pm.isNull()) {
                    genBitmap = pm;
                    genDir = d;
                    break;
                }
            }
        }
        // genex.bmp from the same skin first, then the default skin
        QStringList exDirs;
        if (!genDir.isEmpty()) exDirs << genDir;
        exDirs << defaultSkinDirs();
        for (const QString &d : exDirs) {
            const QString genex = findSkinFile(d, "genex.bmp");
            if (!genex.isEmpty()) {
                QPixmap pm(genex);
                if (!pm.isNull()) {
                    genexBitmap = pm;
                    break;
                }
            }
        }

        // Generic window list colours from genex.bmp
        bgColor = QColor(0, 0, 0);
        fgColor = QColor(0, 255, 0);
        if (!genexBitmap.isNull()) {
            QImage img = genexBitmap.toImage();
            if (img.width() > 50 && img.height() >= 1) {
                const QColor ib = img.pixelColor(48, 0);
                const QColor ifg = img.pixelColor(50, 0);
                if (ib.isValid()) bgColor = ib;
                if (ifg.isValid()) fgColor = ifg;
            }
        }
        // Fall back to the skin's playlist colours when genex.bmp is missing
        if (genexBitmap.isNull() && !dir.isEmpty()) {
            const SkinPlaylistColors pc = parsePleditTxt(dir);
            bgColor = pc.normBg;
            fgColor = pc.normal;
        }
        selColor = QColor(0, 0, 198);
        if (!dir.isEmpty() && !findSkinFile(dir, "pledit.txt").isEmpty())
            selColor = parsePleditTxt(dir).selectBg;

        buildFont();
    }

    // Split a variable-width gen.bmp font row using the delimiter colour at x=0
    void scanFontRow(const QImage &img, int y, const QString &chars, QHash<QChar, GenGlyph> &out) {
        if (img.height() < y + 7 || img.width() < 2) return;
        const QRgb delim = img.pixel(0, y);
        int x = 1;
        for (const QChar &ch : chars) {
            int next = x;
            while (next < img.width() && img.pixel(next, y) != delim)
                ++next;
            GenGlyph g;
            g.x = x;
            g.y = y;
            g.w = next - x;
            g.valid = g.w > 0;
            out.insert(ch, g);
            x = next + 1;
            if (x >= img.width()) break;
        }
    }

    void buildFont() {
        activeGlyphs.clear();
        inactiveGlyphs.clear();
        if (genBitmap.isNull()) return;
        const QImage img = genBitmap.toImage().convertToFormat(QImage::Format_RGB32);
        const QString letters = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
        const QString digits = QStringLiteral("0123456789-:");
        scanFontRow(img, 88, letters, activeGlyphs);
        scanFontRow(img, 96, letters, inactiveGlyphs);
        scanFontRow(img, 72, digits, activeGlyphs);
        scanFontRow(img, 80, digits, inactiveGlyphs);
    }

    GenGlyph glyphFor(QChar ch, bool active) const {
        const QHash<QChar, GenGlyph> &table = active ? activeGlyphs : inactiveGlyphs;
        if (ch == ' ') {
            GenGlyph g;
            g.w = 5;
            g.valid = false;  // space: advance only
            return g;
        }
        return table.value(ch.toUpper(), GenGlyph());
    }

    int titleTextWidth(const QString &title) const {
        int total = 0;
        for (const QChar &ch : title) {
            const GenGlyph g = glyphFor(ch, true);
            total += (ch == ' ') ? 5 : (g.valid ? g.w : 5);
        }
        return total;
    }

    void applyTreeStyle() {
        if (!treeView) return;
        const QString bg = bgColor.name();
        const QString fg = fgColor.name();
        const QString sel = selColor.name();
        treeView->setStyleSheet(QString(
            "QTreeView { background-color: %1; color: %2; border: none; outline: none; }"
            "QTreeView::item:selected { background-color: %3; color: %2; }"
            "QTreeView::branch { background-color: %1; }"
            "QHeaderView::section { background-color: %1; color: %2; border: none; padding: 1px 4px; }"
            "QScrollBar:vertical { background: %1; width: 12px; margin: 0; }"
            "QScrollBar:horizontal { background: %1; height: 12px; margin: 0; }"
            "QScrollBar::handle { background: %3; min-height: 16px; min-width: 16px; }"
            "QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }"
            "QScrollBar::add-page, QScrollBar::sub-page { background: %1; }"
        ).arg(bg, fg, sel));
        if (treeView->viewport())
            treeView->viewport()->setAutoFillBackground(true);
    }
    
    ResizeEdge hitTestResize(QPoint pos) {
        const int w = width();
        const int h = height();
        // Bottom-right resize grip
        if (pos.x() >= w - GenChrome::gripSize && pos.y() >= h - GenChrome::gripSize)
            return (ResizeEdge)(RightEdge | BottomEdge);

        const int edgeSize = 4;
        ResizeEdge edge = NoEdge;
        if (pos.x() < edgeSize) edge = (ResizeEdge)(edge | LeftEdge);
        else if (pos.x() > w - edgeSize) edge = (ResizeEdge)(edge | RightEdge);
        
        if (pos.y() > h - edgeSize) edge = (ResizeEdge)(edge | BottomEdge);
        // The top border is the titlebar drag area, so it is not a resize edge.
        
        return edge;
    }
    
    void updateCursorForEdge(ResizeEdge edge) {
        if (edge == NoEdge) {
            setCursor(Qt::ArrowCursor);
        } else if (edge == (LeftEdge | TopEdge) || edge == (RightEdge | BottomEdge)) {
            setCursor(Qt::SizeFDiagCursor);
        } else if (edge == (RightEdge | TopEdge) || edge == (LeftEdge | BottomEdge)) {
            setCursor(Qt::SizeBDiagCursor);
        } else if (edge & (LeftEdge | RightEdge)) {
            setCursor(Qt::SizeHorCursor);
        } else if (edge & (TopEdge | BottomEdge)) {
            setCursor(Qt::SizeVerCursor);
        }
    }
    
    void updateLayout() {
        // Content sits inside the gen chrome: 20px top, 11px left, 8px right, 14px bottom
        if (treeView) {
            treeView->setGeometry(GenChrome::leftW, GenChrome::titleH,
                                  qMax(0, width() - GenChrome::leftW - GenChrome::rightW),
                                  qMax(0, height() - GenChrome::titleH - GenChrome::bottomH));
        }
    }
    
    QTreeView *treeView = nullptr;
    QFileSystemModel *fileModel = nullptr;
    QPixmap genBitmap;
    QPixmap genexBitmap;
    QColor bgColor = QColor(0, 0, 0);
    QColor fgColor = QColor(0, 255, 0);
    QColor selColor = QColor(0, 0, 198);
    QString skinPath;
    QHash<QChar, GenGlyph> activeGlyphs;
    QHash<QChar, GenGlyph> inactiveGlyphs;
    
    bool isDragging = false;
    bool isResizing = false;
    bool closePressed = false;
    ResizeEdge resizeEdge = NoEdge;
    QPoint dragStartPos;
    QPoint resizeStartPos;
    QRect resizeStartGeometry;
    
    QObject *playlistWindow = nullptr;
};
