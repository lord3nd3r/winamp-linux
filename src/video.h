// video.h — Winamp Video Player Window
#pragma once

#include <QWidget>
#include <QRect>
#include <QSize>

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

// video.bmp regions, as Winamp 5.666 draws them (walkit classic/video.rs,
// matching the Winamp 2.9 video.bmp sheet: 25px title pieces on rows 0 and 21,
// 11x29 and 8x29 sides, 125x38 bottom corners, 25x38 bottom filler).
struct VideoBmpLayout {
    static constexpr int titleH = 20;
    static constexpr int leftW = 11;
    static constexpr int rightW = 8;
    static constexpr int bottomH = 38;
    static constexpr int buttonX = 9;
    static constexpr int buttonW = 15;
    static constexpr int buttonH = 18;
    static constexpr int buttonCount = 5;
    static QRect titleLeft(bool active) { return QRect(0, active ? 0 : 21, 25, 20); }
    static QRect titleText(bool active) { return QRect(26, active ? 0 : 21, 100, 20); }
    static QRect titleFill(bool active) { return QRect(127, active ? 0 : 21, 25, 20); }
    static QRect titleRight(bool active) { return QRect(153, active ? 0 : 21, 25, 20); }
    static QRect sideLeft() { return QRect(127, 42, leftW, 29); }
    static QRect sideRight() { return QRect(139, 42, rightW, 29); }
    static QRect bottomLeft() { return QRect(0, 42, 125, bottomH); }
    static QRect bottomFill() { return QRect(127, 81, 25, bottomH); }
    static QRect bottomRight() { return QRect(0, 81, 125, bottomH); }
    static QRect closePressed() { return QRect(148, 42, 9, 9); }
    static QRect buttonPressed(int index) {
        return QRect(buttonX + index * buttonW + 149, 42, buttonW, buttonH);
    }
    static bool fits(const QSize &sheet);
};

enum class VideoFrameKind { None, VideoBmp, Pledit };

VideoFrameKind resolveVideoFrame(bool hasVideoBmp, bool hasPledit);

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
    void setStatusText(const QString &text);
    void checkSnap();
    void followMain();
    void saveSettings(QSettings &settings) const;
    void loadSettings(QSettings &settings);
    
signals:
    void fullscreenChanged(bool isFullscreen);
    void playPauseRequested();
    void stopRequested();
    void previousRequested();
    void nextRequested();
    void closeRequested();
    void videoOutputLost();
    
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
    void toggleShade();
    void enterFullscreen();
    void exitFullscreen();
    void loadLogo();
    void showContextMenu(const QPoint &globalPos);
    void setSizePercent(int percent);
    void setKeepAspect(bool on);
    void setAlwaysOnTop(bool on);
    void applyVideoSize();
    void applyAspectMode();
    void placeVideoWidget();
    void paintVideoFrame(QPainter &painter);
    void paintPleditFrame(QPainter &painter);
    void drawBitmapText(QPainter &painter, const QString &text, int x, int y);
    QRect contentRect() const;
    int bottomButtonAt(const QPoint &pos) const;
    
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
    bool shadeMode = false;
    int heldControl = -1;
    QString statusText;
    QSize preShadeSize;
    int snapMode = 0;
    int snapOffsetY = 0;
    bool isSnappedToMain = false;
    ResizeEdge resizeEdge = NoEdge;
    QPoint dragStartPos;
    QPoint resizeStartPos;
    QRect resizeStartGeometry;
};
