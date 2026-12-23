// equalizer.h — Winamp Equalizer
#pragma once

#include <QWidget>
#include <QPainter>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QSettings>
#include "constants.h"

class WinampWindow;

class EqualizerWindow : public QWidget {
    Q_OBJECT
public:
    EqualizerWindow(WinampWindow *parent = nullptr);
    
    void setMainWindow(WinampWindow *main) { mainWindow = main; }
    
    void followMain();
    void checkSnap();
    bool isSnapped() const { return isSnappedToMain && snapEdge != 0; }
    void setSnapped(bool snapped) { isSnappedToMain = snapped; snapEdge = snapped ? 1 : 0; }
    // Place flush under the main window and mark docked (Winamp 2.x default).
    void dockBelowMain();
    
    float getBandGainDb(int band) const;
    float getPreampGainDb() const;
    int getBandValue(int band) const;
    int getPreampValue() const;
    bool isEnabled() const;
    bool tryToggleEnabled();
    void toggleAuto() { autoEnabled = !autoEnabled; update(); }
    void setSliderValue(int index, int value) {
        if (index < 0 || index > 10) return;
        (index ? eqValues[index - 1] : preampValue) = qBound(0, value, 63);
        update();
    }
    void autoLoadPreset(const QString &filePath);
    bool isAutoEnabled() const;
    void toggleShadeMode();
    bool isShadeMode() const;
    
    void showPresetsMenu(QPoint globalPos);
    void saveSettings(QSettings &s);
    void loadSettings(QSettings &s);
    
protected:
    void closeEvent(QCloseEvent *event) override;
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    
private:
    void drawEqFrequencyCurve(QPainter &p);
    void drawEqSlider(QPainter &p, int which, int destX);
    void paintModernEQ(QPainter &p);
    void updateSliderFromY(int y);
    void loadPresetFromFile();
    void loadPresetFile(const QString &path);
    void savePresetToFile();
    void deletePresetFile();

    int eqValues[10];
    int preampValue;
    // The DSP path needs QAudioBufferOutput (Qt 6.8+). On older Qt the
    // equalizer cannot change the sound, so it stays off.
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    bool eqEnabled = true;
#else
    bool eqEnabled = false;
#endif
    bool autoEnabled = false;
    bool shadeMode = false;
    int draggingSlider = -1;
    QPoint dragPosition;
    bool isDragging = false;
    WinampWindow *mainWindow = nullptr;
    bool isSnappedToMain = false;
    int snapEdge = 0;  // 0=none, 1=below main, 2=right of main, 3=above main
};
