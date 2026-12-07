#include "video.h"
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
#include "constants.h"
#include "compat.h"
#include "translator.h"
#include <QFile>

VideoWindow::VideoWindow(QWidget *parent) : QWidget(parent) {
        setWindowTitle(TR("win.video.title", "Winamp Video"));
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setAttribute(Qt::WA_DeleteOnClose, false);  // Don't delete on close, just hide
        resize(320, 240);
        setMinimumSize(160, 120);
        setFocusPolicy(Qt::StrongFocus);  // Accept keyboard focus for F/Escape keys
        setMouseTracking(true);  // Enable cursor updates for resize edges
        
        // Create video widget for actual video rendering — inset by resizeMargin
        // so the parent window's edges are exposed for resize mouse events
        videoWidget = new QVideoWidget(this);
        const int m = resizeMargin;
        videoWidget->setGeometry(m, m, 320 - 2 * m, 240 - 2 * m);
        videoWidget->setStyleSheet("background-color: black;");
        videoWidget->setFocusPolicy(Qt::NoFocus);
        videoWidget->setContextMenuPolicy(Qt::NoContextMenu);
        videoWidget->installEventFilter(this);
        applyAspectMode();
        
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
        if (has) {
            videoWidget->show();
        } else {
            videoWidget->hide();
        }
        update();
    }

void VideoWindow::paintEvent(QPaintEvent*) {
        QPainter p(this);
        p.fillRect(rect(), Qt::black);  // Fill border area black
        
        // If no video is playing, show the logo
        if (!hasActiveVideo && !logoPixmap.isNull()) {
            QRect r = rect();
            int xp = (r.width() - logoPixmap.width()) / 2;
            int yp = (r.height() - logoPixmap.height()) / 2;
            p.drawPixmap(xp, yp, logoPixmap);
        }
    }

void VideoWindow::resizeEvent(QResizeEvent*) {
        // Leave a resize margin around the video widget so edges receive mouse events
        // In fullscreen, fill the entire window
        if (isFullScreen()) {
            videoWidget->setGeometry(0, 0, width(), height());
        } else {
            const int m = resizeMargin;
            videoWidget->setGeometry(m, m, width() - 2 * m, height() - 2 * m);
        }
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

void VideoWindow::mousePressEvent(QMouseEvent *event) {
        if (event->button() == Qt::LeftButton && !isFullScreen()) {
            // Check for resize edges first
            ResizeEdge edge = hitTestResize(event->pos());
            if (edge != NoEdge) {
                isResizing = true;
                resizeEdge = edge;
                resizeStartPos = waMouseGlobalPos(event);
                resizeStartGeometry = geometry();
                event->accept();
                return;
            }
            // Otherwise, start dragging
            isDragging = !waSystemMove(this);
            dragStartPos = waMouseGlobalPos(event) - frameGeometry().topLeft();
        } else if (event->button() == Qt::RightButton) {
            showContextMenu(waMouseGlobalPos(event));
        }
    }

void VideoWindow::mouseMoveEvent(QMouseEvent *event) {
        if (isFullScreen()) return;
        
        // Handle resizing
        if (isResizing) {
            QPoint delta = waMouseGlobalPos(event) - resizeStartPos;
            QRect newGeom = resizeStartGeometry;
            
            // Adjust geometry based on resize edge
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
        
        // Handle dragging
        if (isDragging) {
            move(waMouseGlobalPos(event) - dragStartPos);
            return;
        }
        
        // Update cursor for resize edges
        ResizeEdge edge = hitTestResize(event->pos());
        updateCursorForEdge(edge);
    }

void VideoWindow::mouseReleaseEvent(QMouseEvent *event) {
        if (event->button() == Qt::LeftButton) {
            isDragging = false;
            isResizing = false;
            resizeEdge = NoEdge;
        }
    }

void VideoWindow::mouseDoubleClickEvent(QMouseEvent*) {
        toggleFullscreen();
    }

VideoWindow::ResizeEdge VideoWindow::hitTestResize(const QPoint &pos) {
        const int margin = resizeMargin;
        bool atLeft = pos.x() < margin;
        bool atRight = pos.x() >= width() - margin;
        bool atTop = pos.y() < margin;
        bool atBottom = pos.y() >= height() - margin;
        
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
        wasFullscreen = true;
        emit fullscreenChanged(true);
    }

void VideoWindow::exitFullscreen() {
        showNormal();
        wasFullscreen = false;
        emit fullscreenChanged(false);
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
        const bool wasVisible = isVisible();
        setWindowFlag(Qt::WindowStaysOnTopHint, on);
        if (wasVisible)
            show();
    }

void VideoWindow::applyAspectMode() {
        videoWidget->setAspectRatioMode(keepAspectOn ? Qt::KeepAspectRatio : Qt::IgnoreAspectRatio);
    }

void VideoWindow::applyVideoSize() {
        if (isFullScreen() || nativeVideoSize.isEmpty())
            return;
        const int videoW = qMax(1, nativeVideoSize.width() * sizePercentValue / 100);
        const int videoH = qMax(1, nativeVideoSize.height() * sizePercentValue / 100);
        resize(videoW + 2 * resizeMargin, videoH + 2 * resizeMargin);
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
