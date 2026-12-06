#pragma once

#include <QObject>
#include <QString>
#include <QVector>

class QKeyEvent;

// System-wide shortcuts. Off until a binding is enabled. Uses the XDG
// GlobalShortcuts portal on Wayland when that interface answers, and X11
// key grabs when built with xcb and the session is X11. Otherwise media
// keys still go through MPRIS.
class GlobalHotkeys : public QObject {
    Q_OBJECT
public:
    enum Action {
        PlayPause = 0,
        Stop,
        Next,
        Prev,
        VolumeUp,
        VolumeDown,
        ShowHide,
        ActionCount
    };

    struct Binding {
        bool enabled = false;
        QString sequence;
    };

    explicit GlobalHotkeys(QObject *parent = nullptr);
    ~GlobalHotkeys() override;

    static QString actionId(Action action);
    static bool parseSequence(const QString &text, int *key, unsigned *mods);

    void setBinding(Action action, bool enabled, const QString &sequence);
    Binding binding(Action action) const;
    void load(class QSettings &settings);
    void save(class QSettings &settings) const;

    // Install grabs for enabled bindings. Safe to call when nothing is available.
    void apply();
    void release();

    bool portalActive() const { return usingPortal; }
    bool x11Active() const { return usingX11; }
    QString availabilityNote() const;
    void handleX11Key(unsigned keycode, unsigned state);
    void deliver(int action) { emit triggered(action); }

signals:
    void triggered(int action);

private:
    bool tryPortal();
    bool tryX11();

    Binding bindings[ActionCount];
    struct X11Grab {
        unsigned code = 0;
        unsigned mods = 0;
    };

    bool usingPortal = false;
    bool usingX11 = false;
    QString portalSession;
    class QAbstractNativeEventFilter *x11Filter = nullptr;
    QVector<X11Grab> x11Grabs;
};
