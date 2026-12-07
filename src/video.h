// video.h — Winamp Video Player Window
#pragma once

#include <QWidget>

class QVideoWidget;
class QPixmap;
class QMenu;
class QPaintEvent;
class QResizeEvent;
class QShowEvent;
class QCloseEvent;
class QKeyEvent;
class QMouseEvent;
class QSettings;

class VideoWindow : public QWidget {
    Q_OBJECT
    
public:
    VideoWindow(QWidget *parent = nullptr);
    
    QVideoWidget* getVideoWidget();
    void setHasVideo(bool has);
    void setNativeVideoSize(const QSize &size);
    int sizePercent() const { return sizePercentValue; }
    bool keepAspect() const { return keepAspectOn; }
    bool alwaysOnTop() const { return alwaysOnTopOn; }
    QMenu *createContextMenu();
    void saveSettings(QSettings &settings) const;
    void loadSettings(QSettings &settings);
    
signals:
    void fullscreenChanged(bool isFullscreen);
    void playPauseRequested();
    void stopRequested();
    void previousRequested();
    void nextRequested();
    void closeRequested();
    
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void showEvent(QShowEvent*) override;
    void closeEvent(QCloseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent*) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    
private:
    enum ResizeEdge {
        NoEdge = 0,
        LeftEdge = 1,
        RightEdge = 2,
        TopEdge = 4,
        BottomEdge = 8,
        TopLeft = TopEdge | LeftEdge,
        TopRight = TopEdge | RightEdge,
        BottomLeft = BottomEdge | LeftEdge,
        BottomRight = BottomEdge | RightEdge
    };
    
    ResizeEdge hitTestResize(const QPoint &pos);
    void updateCursorForEdge(ResizeEdge edge);
    void toggleFullscreen();
    void enterFullscreen();
    void exitFullscreen();
    void loadLogo();
    void showContextMenu(const QPoint &globalPos);
    void setSizePercent(int percent);
    void setKeepAspect(bool on);
    void setAlwaysOnTop(bool on);
    void applyVideoSize();
    void applyAspectMode();
    
    static constexpr int resizeMargin = 6;
    QVideoWidget *videoWidget;
    QPixmap logoPixmap;
    QSize nativeVideoSize;
    int sizePercentValue = 100;
    bool keepAspectOn = true;
    bool alwaysOnTopOn = false;
    bool hasActiveVideo = false;
    bool isDragging = false;
    bool isResizing = false;
    bool wasFullscreen = false;
    ResizeEdge resizeEdge = NoEdge;
    QPoint dragStartPos;
    QPoint resizeStartPos;
    QRect resizeStartGeometry;
};
