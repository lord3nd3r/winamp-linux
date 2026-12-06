#include "global_hotkeys.h"

#include <cstdlib>

#include <QAbstractNativeEventFilter>
#include <QEventLoop>
#include <QGuiApplication>
#include <QKeySequence>
#include <QRandomGenerator>
#include <QSettings>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>

#if defined(QT_DBUS_LIB)
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDBusObjectPath>
#include <QDBusArgument>

class PortalWatch : public QObject {
    Q_OBJECT
public:
    explicit PortalWatch(QObject *parent) : QObject(parent) {}
    GlobalHotkeys *owner = nullptr;
public slots:
    void activated(const QDBusObjectPath &, const QString &shortcutId, qulonglong,
                   const QVariantMap &) {
        if (!owner)
            return;
        for (int i = 0; i < GlobalHotkeys::ActionCount; ++i) {
            if (GlobalHotkeys::actionId(static_cast<GlobalHotkeys::Action>(i)) == shortcutId) {
                owner->deliver(i);
                return;
            }
        }
    }
};

class PortalReply : public QObject {
    Q_OBJECT
public:
    bool done = false;
    uint code = 2;
    QVariantMap results;
signals:
    void finished();
public slots:
    void response(uint response, const QVariantMap &map) {
        code = response;
        results = map;
        done = true;
        emit finished();
    }
};

static QString portalSender() {
    QString name = QDBusConnection::sessionBus().baseService();
    if (name.startsWith(QLatin1Char(':')))
        name.remove(0, 1);
    return name.replace(QLatin1Char('.'), QLatin1Char('_'));
}

static QString portalRequestPath(const QString &token) {
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2")
        .arg(portalSender(), token);
}

static bool portalInterfacePresent() {
    if (QGuiApplication::platformName() != QLatin1String("wayland"))
        return false;
    QDBusMessage probe = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.DBus.Properties"),
        QStringLiteral("Get"));
    probe << QStringLiteral("org.freedesktop.portal.GlobalShortcuts") << QStringLiteral("version");
    const QDBusMessage reply = QDBusConnection::sessionBus().call(probe, QDBus::Block, 1500);
    return reply.type() != QDBusMessage::ErrorMessage && !reply.arguments().isEmpty();
}
#endif

#if defined(HAVE_XCB_HOTKEYS)
#include <xcb/xcb.h>
#include <xcb/xcb_keysyms.h>
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
#include <qguiapplication_platform.h>
#endif
#endif

namespace {

struct Parsed {
    int key = 0;
    unsigned mods = 0;
    bool ok = false;
};

Parsed parseAccel(const QString &text) {
    Parsed out;
    const QKeySequence seq(text, QKeySequence::PortableText);
    if (seq.isEmpty())
        return out;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QKeyCombination combo = seq[0];
    out.key = int(combo.key());
    const auto keyboard = combo.keyboardModifiers();
#else
    const int packed = seq[0];
    out.key = packed & ~int(Qt::KeyboardModifierMask);
    const Qt::KeyboardModifiers keyboard(packed & int(Qt::KeyboardModifierMask));
#endif
    unsigned mods = 0;
    if (keyboard.testFlag(Qt::ControlModifier)) mods |= 1u;
    if (keyboard.testFlag(Qt::AltModifier)) mods |= 2u;
    if (keyboard.testFlag(Qt::ShiftModifier)) mods |= 4u;
    if (keyboard.testFlag(Qt::MetaModifier)) mods |= 8u;
    out.mods = mods;
    out.ok = out.key != 0;
    return out;
}

#if defined(QT_DBUS_LIB)
QString portalTrigger(const QString &sequence) {
    const Parsed parsed = parseAccel(sequence);
    if (!parsed.ok)
        return sequence;
    QStringList parts;
    if (parsed.mods & 1u) parts << QStringLiteral("CTRL");
    if (parsed.mods & 2u) parts << QStringLiteral("ALT");
    if (parsed.mods & 4u) parts << QStringLiteral("SHIFT");
    if (parsed.mods & 8u) parts << QStringLiteral("SUPER");
    QString key;
    if (parsed.key >= Qt::Key_A && parsed.key <= Qt::Key_Z)
        key = QChar(ushort('a' + (parsed.key - Qt::Key_A)));
    else if (parsed.key >= Qt::Key_0 && parsed.key <= Qt::Key_9)
        key = QChar(ushort('0' + (parsed.key - Qt::Key_0)));
    else if (parsed.key >= Qt::Key_F1 && parsed.key <= Qt::Key_F35)
        key = QStringLiteral("F") + QString::number(1 + parsed.key - Qt::Key_F1);
    else if (parsed.key == Qt::Key_Space)
        key = QStringLiteral("space");
    else
        key = QKeySequence(Qt::Key(parsed.key)).toString(QKeySequence::PortableText).toLower();
    parts << key;
    return parts.join(QLatin1Char('+'));
}
#endif

#if defined(HAVE_XCB_HOTKEYS)
unsigned x11Mods(unsigned mods) {
    unsigned state = 0;
    if (mods & 1u) state |= XCB_MOD_MASK_CONTROL;
    if (mods & 2u) state |= XCB_MOD_MASK_1;
    if (mods & 4u) state |= XCB_MOD_MASK_SHIFT;
    if (mods & 8u) state |= XCB_MOD_MASK_4;
    return state;
}

static xcb_keysym_t qtToKeysym(int key) {
    if (key >= Qt::Key_A && key <= Qt::Key_Z)
        return xcb_keysym_t(key + 32);
    if (key >= Qt::Key_Space && key <= Qt::Key_AsciiTilde)
        return xcb_keysym_t(key);
    if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
        return xcb_keysym_t(0xffbe + (key - Qt::Key_F1));
    switch (key) {
    case Qt::Key_Escape: return 0xff1b;
    case Qt::Key_Tab: return 0xff09;
    case Qt::Key_Backspace: return 0xff08;
    case Qt::Key_Return: return 0xff0d;
    case Qt::Key_Enter: return 0xff8d;
    case Qt::Key_Insert: return 0xff63;
    case Qt::Key_Delete: return 0xffff;
    case Qt::Key_Home: return 0xff50;
    case Qt::Key_End: return 0xff57;
    case Qt::Key_Left: return 0xff51;
    case Qt::Key_Up: return 0xff52;
    case Qt::Key_Right: return 0xff53;
    case Qt::Key_Down: return 0xff54;
    case Qt::Key_PageUp: return 0xff55;
    case Qt::Key_PageDown: return 0xff56;
    default: return 0;
    }
}

static bool keysymMatches(xcb_keysym_t sym, int qtKey) {
    if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z)
        return sym == xcb_keysym_t(qtKey) || sym == xcb_keysym_t(qtKey + 32);
    const xcb_keysym_t want = qtToKeysym(qtKey);
    return want != 0 && sym == want;
}

class X11HotkeyFilter : public QAbstractNativeEventFilter {
public:
    explicit X11HotkeyFilter(GlobalHotkeys *owner) : owner(owner) {}
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    bool nativeEventFilter(const QByteArray &type, void *message, qintptr *) override {
#else
    bool nativeEventFilter(const QByteArray &type, void *message, long *) override {
#endif
        if (type != QByteArrayLiteral("xcb_generic_event_t") || !message)
            return false;
        auto *event = static_cast<xcb_generic_event_t *>(message);
        if ((event->response_type & 0x7f) != XCB_KEY_PRESS)
            return false;
        auto *press = reinterpret_cast<xcb_key_press_event_t *>(event);
        owner->handleX11Key(press->detail, press->state);
        return false;
    }
    GlobalHotkeys *owner = nullptr;
};
#endif

} // namespace

bool GlobalHotkeys::parseSequence(const QString &text, int *key, unsigned *mods) {
    const Parsed parsed = parseAccel(text);
    if (!parsed.ok)
        return false;
    if (key) *key = parsed.key;
    if (mods) *mods = parsed.mods;
    return true;
}

QString GlobalHotkeys::actionId(Action action) {
    switch (action) {
    case PlayPause: return QStringLiteral("play-pause");
    case Stop: return QStringLiteral("stop");
    case Next: return QStringLiteral("next");
    case Prev: return QStringLiteral("previous");
    case VolumeUp: return QStringLiteral("volume-up");
    case VolumeDown: return QStringLiteral("volume-down");
    case ShowHide: return QStringLiteral("show-hide");
    case ActionCount: break;
    }
    return QString();
}

GlobalHotkeys::GlobalHotkeys(QObject *parent) : QObject(parent) {}

GlobalHotkeys::~GlobalHotkeys() {
    release();
}

void GlobalHotkeys::setBinding(Action action, bool enabled, const QString &sequence) {
    if (action < 0 || action >= ActionCount)
        return;
    bindings[action].enabled = enabled;
    bindings[action].sequence = sequence;
}

GlobalHotkeys::Binding GlobalHotkeys::binding(Action action) const {
    if (action < 0 || action >= ActionCount)
        return Binding();
    return bindings[action];
}

void GlobalHotkeys::load(QSettings &settings) {
    settings.beginGroup(QStringLiteral("GlobalHotkeys"));
    for (int i = 0; i < ActionCount; ++i) {
        const QString id = actionId(static_cast<Action>(i));
        bindings[i].enabled = settings.value(id + QStringLiteral("/enabled"), false).toBool();
        bindings[i].sequence = settings.value(id + QStringLiteral("/sequence")).toString();
    }
    settings.endGroup();
}

void GlobalHotkeys::save(QSettings &settings) const {
    settings.beginGroup(QStringLiteral("GlobalHotkeys"));
    for (int i = 0; i < ActionCount; ++i) {
        const QString id = actionId(static_cast<Action>(i));
        settings.setValue(id + QStringLiteral("/enabled"), bindings[i].enabled);
        settings.setValue(id + QStringLiteral("/sequence"), bindings[i].sequence);
    }
    settings.endGroup();
}

QString GlobalHotkeys::availabilityNote() const {
#if defined(QT_DBUS_LIB)
    if (portalInterfacePresent())
        return QStringLiteral("Using the Wayland global shortcuts portal.");
#endif
#if defined(HAVE_XCB_HOTKEYS) && QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    if (QGuiApplication::platformName() == QLatin1String("xcb")) {
        auto *x11 = qApp->nativeInterface<QNativeInterface::QX11Application>();
        if (x11 && x11->connection())
            return QStringLiteral("Using X11 key grabs.");
    }
#endif
    return QStringLiteral("System-wide shortcuts are not available in this session. MPRIS media keys still work.");
}

void GlobalHotkeys::apply() {
    release();
    bool any = false;
    for (const Binding &binding : bindings) {
        if (binding.enabled && !binding.sequence.isEmpty())
            any = true;
    }
    if (!any)
        return;
    if (tryPortal())
        return;
    tryX11();
}

void GlobalHotkeys::release() {
#if defined(HAVE_XCB_HOTKEYS) && QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    auto *x11 = qApp ? qApp->nativeInterface<QNativeInterface::QX11Application>() : nullptr;
    if (x11 && x11->connection()) {
        const xcb_setup_t *setup = xcb_get_setup(x11->connection());
        xcb_screen_t *screen = xcb_setup_roots_iterator(setup).data;
        if (screen) {
            for (const X11Grab &grab : x11Grabs) {
                xcb_ungrab_key(x11->connection(), static_cast<xcb_keycode_t>(grab.code),
                               screen->root, static_cast<uint16_t>(grab.mods));
            }
            xcb_flush(x11->connection());
        }
    }
    x11Grabs.clear();
    if (x11Filter) {
        if (auto *app = QGuiApplication::instance())
            app->removeNativeEventFilter(x11Filter);
        delete x11Filter;
        x11Filter = nullptr;
    }
#elif defined(HAVE_XCB_HOTKEYS)
    x11Grabs.clear();
#endif
    usingPortal = false;
    usingX11 = false;
    portalSession.clear();
}

bool GlobalHotkeys::tryPortal() {
#if defined(QT_DBUS_LIB)
    if (!portalInterfacePresent())
        return false;
    QDBusConnection bus = QDBusConnection::sessionBus();
    const QString handleToken = QStringLiteral("winamp%1").arg(QRandomGenerator::global()->bounded(1, 100000000));
    const QString sessionToken = handleToken + QStringLiteral("s");
    PortalReply createdReply;
    const QString requestPath = portalRequestPath(handleToken);
    if (!bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"), requestPath,
                     QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                     &createdReply, SLOT(response(uint,QVariantMap))))
        return false;
    QVariantMap options;
    options.insert(QStringLiteral("handle_token"), handleToken);
    options.insert(QStringLiteral("session_handle_token"), sessionToken);
    QDBusMessage create = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.GlobalShortcuts"),
        QStringLiteral("CreateSession"));
    create << options;
    const QDBusMessage created = bus.call(create);
    if (created.type() == QDBusMessage::ErrorMessage) {
        bus.disconnect(QStringLiteral("org.freedesktop.portal.Desktop"), requestPath,
                       QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                       &createdReply, SLOT(response(uint,QVariantMap)));
        return false;
    }
    if (!createdReply.done) {
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&createdReply, &PortalReply::finished, &loop, &QEventLoop::quit);
        timer.start(2000);
        loop.exec();
    }
    bus.disconnect(QStringLiteral("org.freedesktop.portal.Desktop"), requestPath,
                   QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                   &createdReply, SLOT(response(uint,QVariantMap)));
    if (!createdReply.done || createdReply.code != 0)
        return false;
    const QVariant handle = createdReply.results.value(QStringLiteral("session_handle"));
    portalSession = handle.canConvert<QDBusObjectPath>()
                        ? handle.value<QDBusObjectPath>().path()
                        : handle.toString();
    if (portalSession.isEmpty())
        return false;

    QDBusArgument shortcuts;
    shortcuts.beginArray();
    for (int i = 0; i < ActionCount; ++i) {
        if (!bindings[i].enabled || bindings[i].sequence.isEmpty())
            continue;
        shortcuts.beginStructure();
        shortcuts << actionId(static_cast<Action>(i));
        QVariantMap fields;
        fields.insert(QStringLiteral("description"), actionId(static_cast<Action>(i)));
        fields.insert(QStringLiteral("preferred_trigger"), portalTrigger(bindings[i].sequence));
        shortcuts << fields;
        shortcuts.endStructure();
    }
    shortcuts.endArray();

    const QString bindToken = handleToken + QStringLiteral("b");
    PortalReply boundReply;
    const QString bindPath = portalRequestPath(bindToken);
    bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"), bindPath,
                QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                &boundReply, SLOT(response(uint,QVariantMap)));
    QVariantMap bindOptions;
    bindOptions.insert(QStringLiteral("handle_token"), bindToken);
    QDBusMessage bind = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.GlobalShortcuts"),
        QStringLiteral("BindShortcuts"));
    bind << QVariant::fromValue(QDBusObjectPath(portalSession));
    bind << QVariant::fromValue(shortcuts);
    bind << QString();
    bind << bindOptions;
    const QDBusMessage bound = bus.call(bind);
    if (bound.type() == QDBusMessage::ErrorMessage)
        return false;
    if (!boundReply.done) {
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&boundReply, &PortalReply::finished, &loop, &QEventLoop::quit);
        timer.start(20000);
        loop.exec();
    }
    bus.disconnect(QStringLiteral("org.freedesktop.portal.Desktop"), bindPath,
                   QStringLiteral("org.freedesktop.portal.Request"), QStringLiteral("Response"),
                   &boundReply, SLOT(response(uint,QVariantMap)));
    if (!boundReply.done || boundReply.code != 0)
        return false;

    auto *watch = new PortalWatch(this);
    watch->owner = this;
    bus.connect(QStringLiteral("org.freedesktop.portal.Desktop"),
                QStringLiteral("/org/freedesktop/portal/desktop"),
                QStringLiteral("org.freedesktop.portal.GlobalShortcuts"),
                QStringLiteral("Activated"),
                watch,
                SLOT(activated(QDBusObjectPath,QString,qulonglong,QVariantMap)));
    usingPortal = true;
    return true;
#else
    return false;
#endif
}

bool GlobalHotkeys::tryX11() {
#if defined(HAVE_XCB_HOTKEYS)
    if (QGuiApplication::platformName() != QLatin1String("xcb"))
        return false;
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    auto *x11 = qApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11 || !x11->connection())
        return false;
    xcb_connection_t *conn = x11->connection();
    const xcb_setup_t *setup = xcb_get_setup(conn);
    xcb_screen_t *screen = xcb_setup_roots_iterator(setup).data;
    if (!screen)
        return false;
    xcb_key_symbols_t *symbols = xcb_key_symbols_alloc(conn);
    if (!symbols)
        return false;
    for (int i = 0; i < ActionCount; ++i) {
        if (!bindings[i].enabled || bindings[i].sequence.isEmpty())
            continue;
        int key = 0;
        unsigned mods = 0;
        if (!parseSequence(bindings[i].sequence, &key, &mods))
            continue;
        const xcb_keysym_t sym = qtToKeysym(key);
        xcb_keycode_t *codes = sym ? xcb_key_symbols_get_keycode(symbols, sym) : nullptr;
        if (!codes)
            continue;
        const unsigned extra[] = {0u, unsigned(XCB_MOD_MASK_LOCK), unsigned(XCB_MOD_MASK_2),
                                  unsigned(XCB_MOD_MASK_LOCK | XCB_MOD_MASK_2)};
        for (int c = 0; codes[c] != XCB_NO_SYMBOL; ++c) {
            for (unsigned mask : extra) {
                const unsigned state = x11Mods(mods) | mask;
                xcb_grab_key(conn, 1, screen->root, static_cast<uint16_t>(state), codes[c],
                             XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
                x11Grabs.append(X11Grab{unsigned(codes[c]), state});
            }
        }
        std::free(codes);
    }
    xcb_key_symbols_free(symbols);
    xcb_flush(conn);
    x11Filter = new X11HotkeyFilter(this);
    qApp->installNativeEventFilter(x11Filter);
    usingX11 = true;
    return true;
#else
    return false;
#endif
#else
    return false;
#endif
}

void GlobalHotkeys::handleX11Key(unsigned keycode, unsigned state) {
#if defined(HAVE_XCB_HOTKEYS)
#if QT_VERSION >= QT_VERSION_CHECK(6, 2, 0)
    auto *x11 = qApp->nativeInterface<QNativeInterface::QX11Application>();
    if (!x11 || !x11->connection())
        return;
    xcb_key_symbols_t *symbols = xcb_key_symbols_alloc(x11->connection());
    if (!symbols)
        return;
    const xcb_keysym_t sym = xcb_key_symbols_get_keysym(symbols, static_cast<xcb_keycode_t>(keycode), 0);
    xcb_key_symbols_free(symbols);
    unsigned mods = 0;
    if (state & XCB_MOD_MASK_CONTROL) mods |= 1u;
    if (state & XCB_MOD_MASK_1) mods |= 2u;
    if (state & XCB_MOD_MASK_SHIFT) mods |= 4u;
    if (state & XCB_MOD_MASK_4) mods |= 8u;
    for (int i = 0; i < ActionCount; ++i) {
        if (!bindings[i].enabled)
            continue;
        int key = 0;
        unsigned want = 0;
        if (!parseSequence(bindings[i].sequence, &key, &want))
            continue;
        if (keysymMatches(sym, key) && want == mods) {
            emit triggered(i);
            return;
        }
    }
#else
    Q_UNUSED(keycode);
    Q_UNUSED(state);
#endif
#else
    Q_UNUSED(keycode);
    Q_UNUSED(state);
#endif
}

#include "global_hotkeys.moc"
