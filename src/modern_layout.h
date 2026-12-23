#pragma once

#include <QColor>
#include <QMap>
#include <QRect>
#include <QVector>
#include <QXmlStreamReader>

// A layout references groups by ID, often before the group is defined.
// Keep their declarations until the bitmap sizes are known.
struct SkinElement {
    QString tag;
    QMap<QString, QString> attributes;
    QString get(const QString &key) const { return attributes.value(key); }
    QString id() const { return get("id").toLower(); }
    int number(const QString &key, int fallback = 0) const {
        bool ok = false;
        int n = get(key).toInt(&ok);
        return ok ? qBound(-8192, n, 8192) : fallback;
    }
};

struct SkinControl : SkinElement {
    QRect rect;
    QString action;
    QString drawer;
    bool vertical() const { return get("orientation") == "vertical"; }
};

class ModernLayout {
    struct Definition {
        SkinElement root;
        QVector<SkinElement> children;
    };
    QMap<QString, Definition> groups;
    QVector<Definition> layouts;
    int budget = 0;

    template<class Lookup>
    void expand(const Definition &def, QRect parent, const QString &drawer,
                const Lookup &bitmap, int depth) {
        if (depth > 12) return;
        for (const auto &e : def.children) {
            if (--budget < 0) return;
            if (e.get("visible") == "0") continue;
            const QString id = e.id();
            int x = parent.x() + e.number("x") + (e.get("relatx") == "1") * parent.width();
            int y = parent.y() + e.number("y") + (e.get("relaty") == "1") * parent.height();
            const auto group = groups.constFind(id);
            const bool isGroup = e.tag == "group";
            if (isGroup && group == groups.constEnd()) continue;
            const auto image = bitmap(e.get("image"));
            int w = e.number("w", isGroup ? group->root.number("w", parent.width()) : image.width());
            int h = e.number("h", isGroup ? group->root.number("h", parent.height()) : image.height());
            if (e.get("relatw") == "1") w += parent.width();
            if (e.get("relath") == "1") h += parent.height();
            if (w <= 0 || h <= 0 || w > 8192 || h > 8192) continue;
            if (isGroup) {
                // Scripted drawer skins store their expanded X in a marker layer.
                QString side = drawer;
                if (id == "leftdrawer" || id == "rightdrawer") {
                    side = id;
                    for (const auto &marker : group->children)
                        if (marker.id() == id + "coords") x = marker.number("x", x);
                }
                expand(*group, QRect(x, y, w, h), side, bitmap, depth + 1);
                continue;
            }
            SkinControl c;
            static_cast<SkinElement &>(c) = e;
            c.drawer = drawer;
            c.rect = QRect(x, y, w, h);
            c.action = e.get("action").toUpper();
            if (id == "shuffle" || id == "repeat") c.action = id.toUpper();
            if (id == "pltoggle" || e.get("param").toLower() == "guid:pl")
                c.action = e.tag == "component" ? "PLAYLIST" : "PL";
            if (id == "eqtoggle") c.action = "EQ";
            if (e.tag == "component" && e.get("param").toLower() == "guid:avs") c.action = "AVS";
            if (id == "avstoggle") c.action = "VIS";
            if (id == "reseteq") c.action = "RESET";
            if (!drawer.isEmpty() && id.startsWith(drawer + "close")) c.action = "HIDE";
            if (!drawer.isEmpty() && id == drawer + "open") continue;
            controls.append(c);
        }
    }

public:
    QSize size;
    QString background;
    QVector<SkinControl> controls;
    bool leftOpen = true, rightOpen = true;
    bool hasEq = false, hasPlaylist = false, hasAvs = false;
    QString eqOpenLayout, eqClosedLayout;

    // Standalone PLEdit uses a separate container from an embedded guid:pl.
    SkinElement playlistContainer, playlistLayout;
    QVector<SkinElement> playlistButtons;
    QMap<QString, QColor> listColors;
    QVector<SkinElement> frameElements() const {
        return groups.value("wasabi.frame.layout").children;
    }

    // Included fragments inherit a copy of the surrounding layout and group.
    struct Cursor {
        QString group;
        int layout = -1;
        bool main = true, playlist = false, inPlaylistLayout = false;
    };
    void read(QXmlStreamReader &xml, Cursor &cursor) {
        const QString tag = xml.name().toString().toLower();
        if (xml.isEndElement()) {
            if (tag == "container") {
                cursor.main = true;
                cursor.playlist = false;
            }
            if (tag == "groupdef") cursor.group.clear();
            if (tag == "layout") {
                cursor.layout = -1;
                cursor.inPlaylistLayout = false;
            }
            return;
        }
        SkinElement e;
        e.tag = tag;
        for (const auto &a : xml.attributes())
            e.attributes.insert(a.name().toString().toLower(), a.value().toString());
        if (tag == "container") {
            cursor.main = e.id() == "main" || e.id() == "player" || e.id().isEmpty();
            cursor.playlist = e.id() == "pledit";
            if (cursor.playlist) playlistContainer = e;
        } else if (tag == "layout" && cursor.playlist && playlistLayout.tag.isEmpty()) {
            cursor.inPlaylistLayout = true;
            playlistLayout = e;
        } else if (tag == "button" && cursor.inPlaylistLayout) {
            playlistButtons.append(e);
        } else if (tag == "color" && e.id().startsWith("wasabi.list.")) {
            const auto parts = e.get("value").split(',');
            if (parts.size() == 3) {
                const QColor color(parts[0].toInt(), parts[1].toInt(), parts[2].toInt());
                if (color.isValid()) listColors.insert(e.id(), color);
            }
        } else if (tag == "groupdef") {
            cursor.group = e.id();
            groups[cursor.group].root = e;
        } else if (tag == "layout" && cursor.main) {
            cursor.layout = layouts.size();
            layouts.append(Definition{e, {}});
        } else if (tag == "group" || tag == "button" || tag == "togglebutton" ||
                   tag == "layer" || tag == "slider" || tag == "text" ||
                   tag == "vis" || tag == "component") {
            if (!cursor.group.isEmpty()) groups[cursor.group].children.append(e);
            else if (cursor.layout >= 0) layouts[cursor.layout].children.append(e);
        }
    }

    template<class Lookup>
    bool select(const QString &id, const Lookup &bitmap) {
        for (const auto &layout : layouts) {
            if (!id.isEmpty() && layout.root.id() != id.toLower()) continue;
            const QString bg = layout.root.get("background");
            const auto pix = bitmap(bg);
            QSize extent(layout.root.number("w", pix.width()), layout.root.number("h", pix.height()));
            if (extent.isEmpty() || extent.width() > 4096 || extent.height() > 4096) continue;
            auto previous = std::move(controls);
            controls.clear();
            budget = 4096;
            const QRect canvas(QPoint(), extent);
            expand(layout, canvas, QString(), bitmap, 0);
            for (const auto &c : controls) {
                if (budget >= 0 && c.action == "PLAY" && canvas.intersects(c.rect)
                        && !bitmap(c.get("image")).isNull()) {
                    hasEq = hasPlaylist = hasAvs = false;
                    eqOpenLayout.clear();
                    eqClosedLayout.clear();
                    for (const auto &item : controls) {
                        if (item.action == "AVS") hasAvs = true;
                        if (item.action == "PLAYLIST") hasPlaylist = true;
                        if (item.action == "EQ_BAND") hasEq = true;
                        if (item.action == "EQ") eqOpenLayout = item.get("param");
                        if (item.id() == "eqclose") eqClosedLayout = item.get("param");
                    }
                    if (!eqOpenLayout.isEmpty()) {
                        leftOpen = hasEq;
                        hasEq = true;
                    }
                    background = bg;
                    size = extent;
                    return true;
                }
            }
            controls = std::move(previous);
        }
        return false;
    }
};
