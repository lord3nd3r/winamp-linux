#include "video.h"
#include "constants.h"
#include "winamp_bitmaps.h"
#include "winamp_window.h"
#include <QVideoWidget>
#include <QPainter>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QContextMenuEvent>
#include <QCloseEvent>
#include <QMenu>
#include <QAction>
#include <QSettings>
#include <QCoreApplication>
#include "compat.h"
#include "translator.h"
#include <QFile>

VideoWindow::VideoWindow(QWidget *parent) : QWidget(parent) {
        setWindowTitle(TR("win.video.title", "Winamp Video"));
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_DeleteOnClose, false);  // Don't delete on close, just hide
        // 250 + one 25px tile, and 20+38 plus four 29px side tiles.
        resize(275, 174);
        setMinimumSize(250, 87);
        setFocusPolicy(Qt::StrongFocus);  // Accept keyboard focus for F/Escape keys
        setMouseTracking(true);  // Enable cursor updates for resize edges
        
        // Create video widget for actual video rendering — inset by resizeMargin
        // so the parent window's edges are exposed for resize mouse events
        videoWidget = new QVideoWidget(this);
        videoWidget->setStyleSheet("background-color: black;");
        videoWidget->setFocusPolicy(Qt::NoFocus);
        videoWidget->setContextMenuPolicy(Qt::NoContextMenu);
        videoWidget->installEventFilter(this);
        applyAspectMode();
        placeVideoWidget();
        
        // Load logo bitmap
        loadLogo();
        
        isDragging = false;
        isResizing = false;
        wasFullscreen = false;
        resizeEdge = NoEdge;
    }

QVideoWidget* VideoWindow::getVideoWidget() { return videoWidget; }

void VideoWindow::setHasVideo(bool has) {
        hasActiveVideo = has;
        placeVideoWidget();
        if (!has && !isFullScreen())
            videoWidget->hide();
        update();
    }

bool VideoBmpLayout::fits(const QSize &sheet) {
    const QRect sprites[] = {
        titleRight(true), titleRight(false), sideLeft(), sideRight(),
        bottomLeft(), bottomFill(), bottomRight(), closePressed(), buttonPressed(4)
    };
    if (sheet.width() <= 0 || sheet.height() <= 0)
        return false;
    for (const QRect &sprite : sprites) {
        if (sprite.x() < 0 || sprite.y() < 0 || sprite.right() >= sheet.width() ||
            sprite.bottom() >= sheet.height())
            return false;
    }
    return true;
}

VideoFrameKind resolveVideoFrame(bool hasVideoBmp, bool hasPledit) {
    if (hasVideoBmp)
        return VideoFrameKind::VideoBmp;
    if (hasPledit)
        return VideoFrameKind::Pledit;
    return VideoFrameKind::None;
}

static VideoFrameKind currentVideoFrame() {
    auto &bmp = WinampBitmaps::instance();
    const bool videoOk = !bmp.video.isNull() && VideoBmpLayout::fits(bmp.video.size());
    return resolveVideoFrame(videoOk, !bmp.pledit.isNull());
}

QRect VideoWindow::contentRect() const {
    if (isFullScreen())
        return rect();
    if (shadeMode)
        return QRect();
    const VideoFrameKind kind = currentVideoFrame();
    if (kind == VideoFrameKind::Pledit)
        return QRect(12, 20, qMax(0, width() - 12 - 20), qMax(0, height() - 20 - 38));
    return QRect(VideoBmpLayout::leftW, VideoBmpLayout::titleH,
                 qMax(0, width() - VideoBmpLayout::leftW - VideoBmpLayout::rightW),
                 qMax(0, height() - VideoBmpLayout::titleH - VideoBmpLayout::bottomH));
}

void VideoWindow::placeVideoWidget() {
    if (shadeMode && !isFullScreen()) {
        videoWidget->hide();
        return;
    }
    if (hasActiveVideo || isFullScreen())
        videoWidget->show();
    videoWidget->setGeometry(contentRect());
}

void VideoWindow::drawBitmapText(QPainter &painter, const QString &text, int x, int y) {
    int cursor = x;
    for (QChar ch : text) {
        const QPoint pos = getTextCharPos(ch);
        if (pos.x() >= 0)
            painter.drawPixmap(cursor, y, WinampBitmaps::instance().text, pos.x(), pos.y(), 5, 6);
        cursor += 5;
    }
}

static void blitSheet(QPainter &painter, const QPixmap &sheet, const QRect &src, int dx, int dy, int dw = -1, int dh = -1) {
    painter.drawPixmap(dx, dy, dw < 0 ? src.width() : dw, dh < 0 ? src.height() : dh,
                       sheet, src.x(), src.y(), src.width(), src.height());
}

void VideoWindow::paintVideoFrame(QPainter &painter) {
    const QPixmap &sheet = WinampBitmaps::instance().video;
    const bool active = isActiveWindow();
    const int w = width();
    const int h = height();
    if (shadeMode) {
        const int row = active ? 0 : 21;
        painter.drawPixmap(0, 0, sheet, 0, row, 25, 20);
        for (int x = 25; x < w - 25; x += 25)
            painter.drawPixmap(x, 0, sheet, 127, row, qMin(25, w - 25 - x), 20);
        painter.drawPixmap(w - 25, 0, sheet, 153, row, 25, 20);
        painter.save();
        painter.setClipRect(28, 4, qMax(0, w - 56), 12);
        drawBitmapText(painter, QStringLiteral("WINAMP VIDEO"), 28, 7);
        painter.restore();
        if (heldControl == 5)
            painter.drawPixmap(w - 11, 3, sheet, 148, 42, 9, 9);
        return;
    }
    const int fills = (w - 150) / 25;
    const int rest = (w - 150) % 25;
    int x = 0;
    blitSheet(painter, sheet, VideoBmpLayout::titleLeft(active), x, 0);
    x = 25;
    if (fills % 2 == 1) {
        painter.drawPixmap(x, 0, sheet, 127, active ? 0 : 21, 12, 20);
        x += 12;
    }
    for (int i = 0; i < fills / 2; ++i) {
        blitSheet(painter, sheet, VideoBmpLayout::titleFill(active), x, 0);
        x += 25;
    }
    blitSheet(painter, sheet, VideoBmpLayout::titleText(active), x, 0);
    x += 100;
    if (fills % 2 == 1) {
        painter.drawPixmap(x, 0, sheet, 127, active ? 0 : 21, 13, 20);
        x += 13;
    }
    for (int i = 0; i < fills / 2; ++i) {
        blitSheet(painter, sheet, VideoBmpLayout::titleFill(active), x, 0);
        x += 25;
    }
    if (rest > 0) {
        painter.drawPixmap(x, 0, rest, 20, sheet, 127, active ? 0 : 21, 25, 20);
        x += rest;
    }
    blitSheet(painter, sheet, VideoBmpLayout::titleRight(active), x, 0);

    int y = VideoBmpLayout::titleH;
    const int side = h - 58;
    for (int drawn = 0; drawn + 29 <= side; drawn += 29) {
        blitSheet(painter, sheet, VideoBmpLayout::sideLeft(), 0, y);
        blitSheet(painter, sheet, VideoBmpLayout::sideRight(), w - VideoBmpLayout::rightW, y);
        y += 29;
    }
    const int sideRest = side % 29;
    if (sideRest > 0) {
        painter.drawPixmap(0, y, VideoBmpLayout::leftW, sideRest, sheet, 127, 42, VideoBmpLayout::leftW, 29);
        painter.drawPixmap(w - VideoBmpLayout::rightW, y, VideoBmpLayout::rightW, sideRest, sheet,
                           139, 42, VideoBmpLayout::rightW, 29);
        y += sideRest;
    }
    blitSheet(painter, sheet, VideoBmpLayout::bottomLeft(), 0, y);
    x = 125;
    for (int drawn = 0; drawn + 25 <= w - 250; drawn += 25) {
        blitSheet(painter, sheet, VideoBmpLayout::bottomFill(), x, y);
        x += 25;
    }
    const int bottomRest = (w - 250) % 25;
    if (bottomRest > 0) {
        painter.drawPixmap(x, y, bottomRest, VideoBmpLayout::bottomH, sheet, 127, 81, 25, VideoBmpLayout::bottomH);
        x += bottomRest;
    }
    blitSheet(painter, sheet, VideoBmpLayout::bottomRight(), x, y);

    if (heldControl >= 0 && heldControl < VideoBmpLayout::buttonCount) {
        const QRect src = VideoBmpLayout::buttonPressed(heldControl);
        painter.drawPixmap(VideoBmpLayout::buttonX + heldControl * VideoBmpLayout::buttonW, h - 29,
                           sheet, src.x(), src.y(), src.width(), src.height());
    }
    if (heldControl == 5)
        painter.drawPixmap(w - 11, 3, sheet, 148, 42, 9, 9);

    painter.save();
    painter.setClipRect(92, h - 27, qMax(0, w - 25 - 92), 14);
    drawBitmapText(painter, statusText.toUpper(), 92, h - 23);
    painter.restore();
}

void VideoWindow::paintPleditFrame(QPainter &painter) {
    const QPixmap &sheet = WinampBitmaps::instance().pledit;
    const int w = width();
    const int h = height();
    const int row = isActiveWindow() ? 0 : 21;
    painter.drawPixmap(0, 0, sheet, 0, row, 25, 20);
    for (int x = 25; x < w - 25; x += 25)
        painter.drawPixmap(x, 0, sheet, 127, row, qMin(25, w - 25 - x), 20);
    painter.drawPixmap(w - 25, 0, sheet, 153, row, 25, 20);
    painter.save();
    painter.setClipRect(28, 4, qMax(0, w - 56), 12);
    drawBitmapText(painter, QStringLiteral("WINAMP VIDEO"), 28, 7);
    painter.restore();
    if (shadeMode)
        return;
    const int bodyBottom = h - 38;
    for (int y = 20; y < bodyBottom; y += 29)
        painter.drawPixmap(0, y, sheet, 0, 42, 12, qMin(29, bodyBottom - y));
    for (int y = 20; y < bodyBottom; y += 29) {
        const int tileH = qMin(29, bodyBottom - y);
        painter.drawPixmap(w - 20, y, sheet, 31, 42, 5, tileH);
        painter.drawPixmap(w - 15, y, sheet, 36, 42, 8, tileH);
        painter.drawPixmap(w - 7, y, sheet, 44, 42, 7, tileH);
    }
    painter.drawPixmap(0, bodyBottom, sheet, 0, 72, 125, 38);
    painter.drawPixmap(w - 150, bodyBottom, sheet, 126, 72, 150, 38);
    for (int x = 125; x < w - 150; x += 25)
        painter.drawPixmap(x, bodyBottom, sheet, 179, 0, qMin(25, w - 150 - x), 38);
}

void VideoWindow::paintEvent(QPaintEvent*) {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, false);
        if (isFullScreen()) {
            painter.fillRect(rect(), Qt::black);
            return;
        }
        const VideoFrameKind kind = currentVideoFrame();
        if (kind == VideoFrameKind::VideoBmp)
            paintVideoFrame(painter);
        else if (kind == VideoFrameKind::Pledit)
            paintPleditFrame(painter);
        else
            painter.fillRect(rect(), Qt::black);
        if (!shadeMode && !hasActiveVideo && !logoPixmap.isNull()) {
            const QRect hole = contentRect();
            painter.drawPixmap(hole.x() + (hole.width() - logoPixmap.width()) / 2,
                               hole.y() + (hole.height() - logoPixmap.height()) / 2, logoPixmap);
        }
    }

void VideoWindow::resizeEvent(QResizeEvent*) {
        placeVideoWidget();
    }

void VideoWindow::showEvent(QShowEvent*) {
        // Track fullscreen state when shown
        bool nowFullscreen = isFullScreen();
        if (nowFullscreen != wasFullscreen) {
            wasFullscreen = nowFullscreen;
            emit fullscreenChanged(nowFullscreen);
        }
    }

void VideoWindow::keyPressEvent(QKeyEvent *event) {
        // F or F11 toggles fullscreen, Escape exits fullscreen or closes window
        const bool altEnter = event->key() == Qt::Key_Return &&
                              (event->modifiers() & Qt::AltModifier);
        if (event->key() == Qt::Key_F || event->key() == Qt::Key_F11 || altEnter) {
            toggleFullscreen();
        } else if (event->key() == Qt::Key_Escape) {
            if (isFullScreen())
                exitFullscreen();
        } else {
            QWidget::keyPressEvent(event);
        }
    }

int VideoWindow::bottomButtonAt(const QPoint &pos) const {
    if (shadeMode || isFullScreen() || currentVideoFrame() != VideoFrameKind::VideoBmp)
        return -1;
    if (pos.y() < height() - 29 || pos.y() >= height() - 29 + VideoBmpLayout::buttonH)
        return -1;
    const int local = pos.x() - VideoBmpLayout::buttonX;
    if (local < 0 || local >= VideoBmpLayout::buttonCount * VideoBmpLayout::buttonW)
        return -1;
    return local / VideoBmpLayout::buttonW;
}

void VideoWindow::mousePressEvent(QMouseEvent *event) {
        if (event->button() == Qt::RightButton) {
            showContextMenu(waMouseGlobalPos(event));
            return;
        }
        if (event->button() != Qt::LeftButton || isFullScreen())
            return;
        const int x = event->pos().x();
        const int y = event->pos().y();
        if (y < VideoBmpLayout::titleH) {
            if (x >= width() - 11 && x < width() - 2 && y >= 3 && y < 12) {
                heldControl = 5;
                update();
                event->accept();
                return;
            }
            if (x >= width() - 20 && x < width() - 11 && y >= 3 && y < 12) {
                heldControl = 6;
                event->accept();
                return;
            }
        }
        const int button = bottomButtonAt(event->pos());
        if (button >= 0) {
            heldControl = button;
            update();
            event->accept();
            return;
        }
        if (!shadeMode) {
            ResizeEdge edge = hitTestResize(event->pos());
            if (edge != NoEdge) {
                isResizing = true;
                resizeEdge = edge;
                resizeStartPos = waMouseGlobalPos(event);
                resizeStartGeometry = geometry();
                event->accept();
                return;
            }
        }
        if (y < VideoBmpLayout::titleH || !contentRect().contains(event->pos())) {
            isDragging = !waSystemMove(this);
            dragStartPos = waMouseGlobalPos(event) - frameGeometry().topLeft();
        }
        event->accept();
    }

void VideoWindow::mouseMoveEvent(QMouseEvent *event) {
        if (isFullScreen()) return;
        
        // Handle resizing
        if (isResizing) {
            const QPoint delta = waMouseGlobalPos(event) - resizeStartPos;
            QSize next = resizeStartGeometry.size();
            if (resizeEdge & RightEdge)
                next.setWidth(resizeStartGeometry.width() + delta.x());
            if (resizeEdge & BottomEdge)
                next.setHeight(resizeStartGeometry.height() + delta.y());
            int w = qMax(minimumWidth(), next.width());
            int h = qMax(minimumHeight(), next.height());
            w = 250 + ((w - 250) / 25) * 25;
            h = 58 + qMax(1, (h - 58) / 29) * 29;
            resize(w, h);
            return;
        }
        
        // Handle dragging
        if (isDragging) {
            move(waMouseGlobalPos(event) - dragStartPos);
            checkSnap();
            return;
        }
        
        // Update cursor for resize edges
        ResizeEdge edge = hitTestResize(event->pos());
        updateCursorForEdge(edge);
    }

void VideoWindow::mouseReleaseEvent(QMouseEvent *event) {
        if (event->button() == Qt::LeftButton) {
            if (heldControl == 5 && event->pos().x() >= width() - 11 && event->pos().y() < 12)
                close();
            else if (heldControl == 6)
                toggleShade();
            else if (heldControl >= 0 && heldControl == bottomButtonAt(event->pos())) {
                if (heldControl == 0)
                    toggleFullscreen();
                else if (heldControl == 1)
                    setSizePercent(100);
                else if (heldControl == 2)
                    setSizePercent(200);
                else
                    showContextMenu(waMouseGlobalPos(event));
            }
            heldControl = -1;
            if (isDragging)
                checkSnap();
            isDragging = false;
            isResizing = false;
            resizeEdge = NoEdge;
            update();
        }
    }

void VideoWindow::mouseDoubleClickEvent(QMouseEvent *event) {
        if (!isFullScreen() && event->pos().y() < VideoBmpLayout::titleH)
            toggleShade();
        else
            toggleFullscreen();
    }

VideoWindow::ResizeEdge VideoWindow::hitTestResize(const QPoint &pos) {
        if (shadeMode || isFullScreen() || bottomButtonAt(pos) >= 0)
            return NoEdge;
        const int margin = 8;
        bool atLeft = false;
        bool atRight = pos.x() >= width() - margin;
        bool atTop = false;
        bool atBottom = pos.y() >= height() - VideoBmpLayout::bottomH && pos.x() >= width() - 25;
        
        int edge = NoEdge;
        if (atLeft) edge |= LeftEdge;
        if (atRight) edge |= RightEdge;
        if (atTop) edge |= TopEdge;
        if (atBottom) edge |= BottomEdge;
        
        return static_cast<ResizeEdge>(edge);
    }

void VideoWindow::updateCursorForEdge(ResizeEdge edge) {
        QCursor cursor;
        switch (edge) {
            case TopLeft:
            case BottomRight:
                cursor = Qt::SizeFDiagCursor;
                break;
            case TopRight:
            case BottomLeft:
                cursor = Qt::SizeBDiagCursor;
                break;
            case LeftEdge:
            case RightEdge:
                cursor = Qt::SizeHorCursor;
                break;
            case TopEdge:
            case BottomEdge:
                cursor = Qt::SizeVerCursor;
                break;
            default:
                cursor = Qt::ArrowCursor;
                break;
        }
        setCursor(cursor);
        videoWidget->setCursor(cursor);
    }

void VideoWindow::toggleFullscreen() {
        if (isFullScreen()) {
            exitFullscreen();
        } else {
            enterFullscreen();
        }
    }

void VideoWindow::enterFullscreen() {
        showFullScreen();
        show();
        wasFullscreen = true;
        placeVideoWidget();
        emit fullscreenChanged(true);
        emit videoOutputLost();
    }

void VideoWindow::exitFullscreen() {
        showNormal();
        show();
        wasFullscreen = false;
        placeVideoWidget();
        emit fullscreenChanged(false);
        emit videoOutputLost();
    }

void VideoWindow::toggleShade() {
        shadeMode = !shadeMode;
        if (shadeMode) {
            preShadeSize = size();
            setFixedHeight(VideoBmpLayout::titleH);
        } else {
            setMinimumHeight(87);
            setMaximumHeight(QWIDGETSIZE_MAX);
            if (preShadeSize.isValid())
                resize(preShadeSize);
        }
        placeVideoWidget();
        update();
    }

void VideoWindow::setStatusText(const QString &text) {
        if (statusText == text)
            return;
        statusText = text;
        update();
    }

void VideoWindow::checkSnap() {
        if (!parentWidget())
            return;
        WinampWindow *mainWindow = static_cast<WinampWindow *>(parentWidget());
        if (!waCanPositionWindows() || !g_snapWindowsEnabled) {
            isSnappedToMain = false;
            snapMode = 0;
            return;
        }
        const int snapDist = g_snapDistance;
        const QPoint mainPos = mainWindow->pos();
        const QSize mainSize = mainWindow->size();
        const QPoint myPos = pos();
        const QSize mySize = size();
        if (qAbs(myPos.x() - (mainPos.x() + mainSize.width())) <= snapDist &&
            qAbs(myPos.y() - mainPos.y()) <= snapDist) {
            move(mainPos.x() + mainSize.width(), mainPos.y());
            snapMode = 1;
            snapOffsetY = 0;
            isSnappedToMain = true;
            return;
        }
        if (qAbs(myPos.x() - (mainPos.x() + mainSize.width())) <= snapDist &&
            myPos.y() + mySize.height() > mainPos.y() - snapDist &&
            myPos.y() < mainPos.y() + mainSize.height() + snapDist) {
            move(mainPos.x() + mainSize.width(), myPos.y());
            snapMode = 1;
            snapOffsetY = myPos.y() - mainPos.y();
            isSnappedToMain = true;
            return;
        }
        const int eqH = g_isModernSkin ? 113 : 116;
        if (qAbs(myPos.x() - mainPos.x()) <= snapDist &&
            qAbs(myPos.y() - (mainPos.y() + mainSize.height() + eqH)) <= snapDist) {
            move(mainPos.x(), mainPos.y() + mainSize.height() + eqH);
            snapMode = 2;
            isSnappedToMain = true;
            return;
        }
        if (qAbs(myPos.x() - mainPos.x()) <= snapDist &&
            qAbs(myPos.y() - (mainPos.y() + mainSize.height())) <= snapDist) {
            move(mainPos.x(), mainPos.y() + mainSize.height());
            snapMode = 3;
            isSnappedToMain = true;
            return;
        }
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

void VideoWindow::followMain() {
        if (!parentWidget())
            return;
        WinampWindow *mainWindow = static_cast<WinampWindow *>(parentWidget());
        if (!isVisible() || snapMode == 0 || !waCanPositionWindows())
            return;
        const QPoint mainPos = mainWindow->pos();
        switch (snapMode) {
        case 1:
            move(mainPos.x() + mainWindow->width(), mainPos.y() + snapOffsetY);
            break;
        case 2:
            move(mainPos.x(), mainPos.y() + mainWindow->height() + (g_isModernSkin ? 113 : 116));
            break;
        case 3:
            move(mainPos.x(), mainPos.y() + mainWindow->height());
            break;
        case 4:
            move(mainPos.x() - width(), mainPos.y());
            break;
        default:
            break;
        }
    }

void VideoWindow::closeEvent(QCloseEvent *event) {
        event->ignore();
        if (isFullScreen())
            exitFullscreen();
        hide();
        emit closeRequested();
    }

bool VideoWindow::eventFilter(QObject *watched, QEvent *event) {
        if (watched != videoWidget)
            return QWidget::eventFilter(watched, event);
        if (event->type() == QEvent::MouseButtonPress) {
            auto *mouse = static_cast<QMouseEvent *>(event);
            if (mouse->button() == Qt::RightButton) {
                showContextMenu(waMouseGlobalPos(mouse));
                return true;
            }
        } else if (event->type() == QEvent::MouseButtonDblClick) {
            toggleFullscreen();
            return true;
        } else if (event->type() == QEvent::ContextMenu) {
            auto *menuEvent = static_cast<QContextMenuEvent *>(event);
            showContextMenu(menuEvent->globalPos());
            return true;
        } else if (event->type() == QEvent::KeyPress) {
            keyPressEvent(static_cast<QKeyEvent *>(event));
            return true;
        }
        return QWidget::eventFilter(watched, event);
    }

void VideoWindow::setNativeVideoSize(const QSize &size) {
        if (!size.isValid() || size.isEmpty() || size == nativeVideoSize)
            return;
        nativeVideoSize = size;
        applyVideoSize();
    }

void VideoWindow::setSizePercent(int percent) {
        if (percent != 50 && percent != 100 && percent != 200)
            percent = 100;
        sizePercentValue = percent;
        applyVideoSize();
    }

void VideoWindow::setKeepAspect(bool on) {
        keepAspectOn = on;
        applyAspectMode();
    }

void VideoWindow::setAlwaysOnTop(bool on) {
        alwaysOnTopOn = on;
        waSetStayOnTop(this, on);
        emit videoOutputLost();
    }

void VideoWindow::applyAspectMode() {
        videoWidget->setAspectRatioMode(keepAspectOn ? Qt::KeepAspectRatio : Qt::IgnoreAspectRatio);
    }

void VideoWindow::applyVideoSize() {
        if (isFullScreen() || shadeMode || nativeVideoSize.isEmpty())
            return;
        const int videoW = qMax(1, nativeVideoSize.width() * sizePercentValue / 100);
        const int videoH = qMax(1, nativeVideoSize.height() * sizePercentValue / 100);
        const QRect frame = contentRect();
        resize(videoW + (width() - frame.width()), videoH + (height() - frame.height()));
    }

void VideoWindow::showContextMenu(const QPoint &globalPos) {
        QMenu *menu = createContextMenu();
        menu->exec(globalPos);
        menu->deleteLater();
    }

QMenu *VideoWindow::createContextMenu() {
        auto *menu = new QMenu(this);
        menu->setStyleSheet(kWinampMenuStyle);
        QAction *full = menu->addAction(QStringLiteral("Fullscreen\tAlt+Enter"));
        connect(full, &QAction::triggered, this, &VideoWindow::toggleFullscreen);

        QMenu *size = menu->addMenu(QStringLiteral("Size"));
        size->setStyleSheet(kWinampMenuStyle);
        const struct { const char *label; int percent; } sizes[] = {
            {"50%", 50}, {"100%", 100}, {"200%", 200}
        };
        for (const auto &entry : sizes) {
            QAction *action = size->addAction(QString::fromUtf8(entry.label));
            action->setCheckable(true);
            action->setChecked(sizePercentValue == entry.percent);
            const int percent = entry.percent;
            connect(action, &QAction::triggered, this, [this, percent] { setSizePercent(percent); });
        }

        QAction *aspect = menu->addAction(QStringLiteral("Keep aspect ratio"));
        aspect->setCheckable(true);
        aspect->setChecked(keepAspectOn);
        connect(aspect, &QAction::triggered, this, [this, aspect] { setKeepAspect(aspect->isChecked()); });

        QAction *top = menu->addAction(QStringLiteral("Always on top"));
        top->setCheckable(true);
        top->setChecked(alwaysOnTopOn);
        connect(top, &QAction::triggered, this, [this, top] { setAlwaysOnTop(top->isChecked()); });

        menu->addSeparator();
        connect(menu->addAction(QStringLiteral("Play/Pause")), &QAction::triggered,
                this, &VideoWindow::playPauseRequested);
        connect(menu->addAction(QStringLiteral("Stop")), &QAction::triggered,
                this, &VideoWindow::stopRequested);
        connect(menu->addAction(QStringLiteral("Previous")), &QAction::triggered,
                this, &VideoWindow::previousRequested);
        connect(menu->addAction(QStringLiteral("Next")), &QAction::triggered,
                this, &VideoWindow::nextRequested);
        menu->addSeparator();
        connect(menu->addAction(QStringLiteral("Close")), &QAction::triggered, this, &VideoWindow::close);
        return menu;
    }

void VideoWindow::saveSettings(QSettings &settings) const {
        settings.beginGroup(QStringLiteral("Video"));
        settings.setValue(QStringLiteral("alwaysOnTop"), alwaysOnTopOn);
        settings.setValue(QStringLiteral("keepAspect"), keepAspectOn);
        settings.setValue(QStringLiteral("sizePercent"), sizePercentValue);
        settings.endGroup();
    }

void VideoWindow::loadSettings(QSettings &settings) {
        settings.beginGroup(QStringLiteral("Video"));
        setKeepAspect(settings.value(QStringLiteral("keepAspect"), true).toBool());
        int percent = settings.value(QStringLiteral("sizePercent"), 100).toInt();
        if (percent != 50 && percent != 100 && percent != 200)
            percent = 100;
        setSizePercent(percent);
        setAlwaysOnTop(settings.value(QStringLiteral("alwaysOnTop"), false).toBool());
        settings.endGroup();
    }

void VideoWindow::loadLogo() {
        // Try to load video_logo.bmp from skin
        QString appDir = QCoreApplication::applicationDirPath();
        QStringList paths = {
            "skins/default/video_logo.bmp",
            "assets/video_logo.bmp"
        };
        for (const QString &root : winampDataRoots(appDir)) {
            paths << (root + "/skins/default/video_logo.bmp")
                  << (root + "/resource/video_logo.bmp");
        }
        
        for (const QString &path : paths) {
            if (QFile::exists(path)) {
                logoPixmap = QPixmap(path);
                if (!logoPixmap.isNull()) {
                    break;
                }
            }
        }
    }
