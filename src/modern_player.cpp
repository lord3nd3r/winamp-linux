#include "winamp_window.h"
#include <QBitmap>

namespace {
QColor skinColor(const QString &rgb) {
    const auto parts = rgb.split(',');
    if (parts.size() != 3) return Qt::white;
    return QColor(parts[0].toInt(), parts[1].toInt(), parts[2].toInt());
}

constexpr int rowHeight = 14;
}

bool WinampWindow::modernVisible(const SkinControl &c) const {
    const auto &layout = modernSkin.layout;
    if (c.drawer.isEmpty()) {
        if (c.action == "PLAYLIST" && !layout.rightOpen) return false;
        if ((c.action == "EQ_BAND" || c.action == "EQ_PREAMP") && !layout.leftOpen) return false;
    }
    if (c.drawer == "leftdrawer" && !layout.leftOpen) return false;
    if (c.drawer == "rightdrawer" && !layout.rightOpen) return false;
    // Some scripts swap two buttons that occupy the same space.
    if (c.action == "PLAY" || c.action == "PAUSE") {
        const bool playing = player->playbackState() == QMediaPlayer::PlayingState;
        if ((c.action == "PLAY") == playing) {
            for (const auto &other : layout.controls)
                if (other.action == (playing ? "PAUSE" : "PLAY") &&
                    other.rect.topLeft() == c.rect.topLeft()) return false;
        }
    }
    if (c.id() == "mono") return mediaChannels == 1;
    if (c.id() == "stereo") return mediaChannels > 1;
    return true;
}

// eqBtnOn and plBtnOn retain the user's standalone window preferences even
// while a skin supplies its own controls.
void WinampWindow::syncStandalonePanels() {
    eqWindow->setVisible(isVisible() && eqBtnOn && !modernSkin.layout.hasEq);
    playlistWindow->setVisible(isVisible() && plBtnOn && !modernSkin.layout.hasPlaylist);
}

void WinampWindow::togglePanel(bool eq) {
    auto &layout = modernSkin.layout;
    if (eq ? layout.hasEq : layout.hasPlaylist) {
        bool &open = eq ? layout.leftOpen : layout.rightOpen;
        const QString target = eq ? (open ? layout.eqClosedLayout : layout.eqOpenLayout) : QString();
        if (!target.isEmpty()) {
            if (!modernSkin.selectLayout(target)) return;
        } else {
            open = !open;
        }
        refreshModernLayout();
        return;
    }
    bool &visible = eq ? eqBtnOn : plBtnOn;
    visible = !visible;
    syncStandalonePanels();
    if (visible && eq && !eqWindow->isSnapped()) eqWindow->dockBelowMain();
    if (visible && !eq && !playlistWindow->isSnapped()) playlistWindow->dockRightOfMain();
    reflowDockedWindows();
    update();
}

void WinampWindow::wheelEvent(QWheelEvent *event) {
#if QT_VERSION >= QT_VERSION_CHECK(5, 14, 0)
    const QPoint pos = event->position().toPoint();
#else
    const QPoint pos = event->pos();
#endif
    const int index = isModernSkin ? modernHit(pos) : -1;
    if (index >= 0 && modernSkin.layout.controls[index].action == "PLAYLIST") {
        const int rows = modernSkin.layout.controls[index].rect.height() / rowHeight;
        const int delta = event->angleDelta().y();
        if (delta) inlineFirst = qBound(0, inlineFirst + (delta > 0 ? -1 : 1),
                                       qMax(0, playlistWindow->trackCount() - rows));
        event->accept();
        update();
        return;
    }
    QWidget::wheelEvent(event);
}

void WinampWindow::paintInlinePlaylist(QPainter &p, QRect r) {
    const int rows = r.height() / rowHeight;
    const int count = playlistWindow->trackCount();
    const int playing = playlistWindow->playingTrackIndex();
    if (!rows) return;
    if (inlinePlaying != playing) {
        inlinePlaying = playing;
        if (playing >= 0 && (playing < inlineFirst || playing >= inlineFirst + rows))
            inlineFirst = playing - rows / 2;
    }
    inlineFirst = qBound(0, inlineFirst, qMax(0, count - rows));
    p.save();
    p.setClipRect(r);
    QFont font;
    font.setPixelSize(11);
    p.setFont(font);
    if (count > rows) {
        const int h = qMax(5, r.height() * rows / count);
        const int y = r.y() + (r.height() - h) * inlineFirst / (count - rows);
        p.fillRect(r.right() - 2, r.y(), 3, r.height(), Qt::black);
        p.fillRect(r.right() - 2, y, 3, h, Qt::white);
        r.adjust(0, 0, -6, 0);
    }
    for (int j = 0; j < rows && inlineFirst + j < count; ++j) {
        const int row = inlineFirst + j;
        QRect line(r.x(), r.y() + j * rowHeight, r.width(), rowHeight);
        p.setPen(row == playing ? Qt::green : Qt::white);
        const qint64 seconds = playlistWindow->durationAt(row) / 1000;
        if (seconds > 0) {
            QString time = QString("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
            p.drawText(line, Qt::AlignVCenter | Qt::AlignRight, time);
            line.setRight(line.right() - p.fontMetrics().boundingRect(time).width() - 5);
        }
        QString label = playlistWindow->spanAt(row).title;
        if (label.isEmpty()) label = QFileInfo(playlistWindow->trackAt(row)).completeBaseName();
        label = QString("%1. %2").arg(row + 1).arg(label);
        p.drawText(line, Qt::AlignVCenter, p.fontMetrics().elidedText(label, Qt::ElideRight, line.width()));
    }
    p.restore();
}

void WinampWindow::refreshModernLayout() {
    syncStandalonePanels();
    modernPressed = modernHovered = -1;
    applyWindowSize();
    // Use the actual artwork to shape a non-rectangular player. Recompute
    // only when switching layouts or opening/closing a drawer.
    QPixmap shape(size());
    shape.fill(Qt::transparent);
    QPainter painter(&shape);
    painter.drawPixmap(rect(), modernSkin.getBitmap(modernSkin.layout.background));
    for (const auto &c : modernSkin.layout.controls) {
        if (!modernVisible(c)) continue;
        if (c.tag == "layer") painter.drawPixmap(c.rect, modernSkin.getBitmap(c.get("image")));
        else if (!c.action.isEmpty()) painter.fillRect(c.rect, Qt::black);
    }
    painter.end();
    const auto mask = shape.mask();
    if (mask.isNull()) clearMask();
    else setMask(mask);
    reflowDockedWindows();
    update();
}

int WinampWindow::modernHit(QPoint pos) const {
    const auto &items = modernSkin.layout.controls;
    for (int i = items.size() - 1; i >= 0; --i) {
        const auto &c = items[i];
        if (c.rect.contains(pos) && !c.action.isEmpty() && modernVisible(c)) return i;
    }
    return -1;
}

void WinampWindow::modernSlide(const SkinControl &c, QPoint pos) {
    const auto thumb = modernSkin.getBitmap(c.get("thumb"));
    const bool vertical = c.vertical();
    const int length = vertical ? c.rect.height() : c.rect.width();
    const int handle = vertical ? thumb.height() : thumb.width();
    const int offset = vertical ? c.rect.bottom() - pos.y() : pos.x() - c.rect.left();
    const double f = qBound(0., (offset - handle / 2.) / qMax(1, length - handle), 1.);
    if (c.action == "SEEK" && trackLengthMs() > 0) seekDragPos = qRound64(f * trackLengthMs());
    else if (c.action == "VOLUME") setPluginVolume(qRound(f * 255));
    else if (c.action == "PAN") {
        balance = qRound(f * 254) - 127;
        if (qAbs(balance) < 10) balance = 0;
    } else if (c.action == "EQ_BAND" || c.action == "EQ_PREAMP") {
        const int band = c.action == "EQ_PREAMP" ? 0 : c.number("param");
        eqWindow->setSliderValue(band, qRound(f * 63));
    }
    update();
}

void WinampWindow::modernAction(SkinControl c, QPoint pos) {
    const auto &a = c.action;
    auto &layout = modernSkin.layout;
    if (a == "PLAY") playOrResume();
    else if (a == "PAUSE") player->pause();
    else if (a == "STOP") stopPlayback();
    else if (a == "PREV") playPrevious();
    else if (a == "NEXT") playNext();
    else if (a == "EJECT") openFile();
    else if (a == "CLOSE") close();
    else if (a == "MINIMIZE") showMinimized();
    else if (a == "REPEAT") cycleRepeat();
    else if (a == "SHUFFLE") shuffleOn = !shuffleOn;
    else if (a == "VIS" && layout.hasAvs) {
        inlineAvs.setEnabled(!inlineAvs.enabled());
    } else if (a == "AVS" && inlineAvs.enabled()) {
        inlineAvs.nextPreset();
    } else if (a == "VIS") openMilkdrop();
    else if (a == "EQ_TOGGLE") eqWindow->tryToggleEnabled();
    else if (a == "EQ_AUTO") eqWindow->toggleAuto();
    else if (a == "MENU" && c.get("param") == "presets") eqWindow->showPresetsMenu(mapToGlobal(pos));
    else if (a == "RESET") {
        for (int i = 0; i <= 10; ++i) eqWindow->setSliderValue(i, 31);
    } else if (a == "SWITCH") {
        if (modernSkin.selectLayout(c.get("param"))) refreshModernLayout();
    } else if (a == "HIDE") {
        (c.drawer == "leftdrawer" ? layout.leftOpen : layout.rightOpen) = false;
        refreshModernLayout();
    } else if (a == "PL" || a == "EQ") {
        togglePanel(a == "EQ");
    } else if (a == "PLAYLIST") {
        const int offset = (pos.y() - c.rect.y()) / rowHeight;
        if (offset >= c.rect.height() / rowHeight) return;
        const int row = inlineFirst + offset;
        if (row < playlistWindow->trackCount()) {
            playlistWindow->setCurrentTrackIndex(row);
            playTrack(playlistWindow->trackAt(row));
        }
    } else if (a == "MUTE") {
        if (volume) { savedMuteVolume = volume; setPluginVolume(0); }
        else setPluginVolume(savedMuteVolume);
    }
}

void WinampWindow::paintModern(QPainter &p) {
    const auto &layout = modernSkin.layout;
    p.fillRect(rect(), Qt::black);
    p.drawPixmap(rect(), modernSkin.getBitmap(layout.background));
    const bool showAvs = inlineAvs.enabled() && !inlineAvs.frame().isNull() &&
                         player->playbackState() != QMediaPlayer::StoppedState;
    const double progress = trackLengthMs() > 0 ? double(shownPosition()) / trackLengthMs() : 0.;
    for (int i = 0; i < layout.controls.size(); ++i) {
        const auto &c = layout.controls[i];
        if (!modernVisible(c)) continue;
        const QRect r = c.rect;
        const auto &a = c.action;
        if (c.tag == "slider") {
            double f = 0;
            if (a == "VOLUME") f = volume / 255.;
            else if (a == "PAN") f = (balance + 127) / 254.;
            else if (a == "SEEK") f = progress;
            else if (a == "EQ_BAND") f = eqWindow->getBandValue(c.number("param") - 1) / 63.;
            else if (a == "EQ_PREAMP") f = eqWindow->getPreampValue() / 63.;
            const auto thumb = modernSkin.getBitmap(c.get("thumb"));
            const int dx = r.width() - thumb.width(), dy = r.height() - thumb.height();
            p.drawPixmap(r.x() + qRound(dx * (c.vertical() ? .5 : f)),
                         r.y() + qRound(dy * (c.vertical() ? 1. - f : .5)), thumb);
        } else if (c.tag == "text") {
            const int seconds = shownPosition() / 1000;
            QString label = c.get("text");
            if (c.get("display") == "time")
                label = QString("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
            if (c.get("display") == "songname")
                label = metaTitle.isEmpty() ? QFileInfo(currentFile).completeBaseName() : metaTitle;
            QFont font;
            font.setPixelSize(qBound(1, c.number("fontsize", 12), r.height()));
            p.setFont(font);
            p.setPen(skinColor(c.get("color")));
            p.drawText(r, Qt::AlignCenter, p.fontMetrics().elidedText(label, Qt::ElideRight, r.width()));
        } else if (a == "PLAYLIST") {
            paintInlinePlaylist(p, r);
        } else if (a == "AVS") {
            if (showAvs) p.drawImage(r, inlineAvs.frame());
        } else if (c.tag == "vis") {
            if (layout.hasAvs && showAvs) continue;
            const bool stopped = player->playbackState() == QMediaPlayer::StoppedState;
            if (r.height() >= 80 && (stopped || !mediaChannels)) {
                QString title = metaTitle.isEmpty() ? QFileInfo(currentFile).completeBaseName() : metaTitle;
                if (title.isEmpty()) {
                    const int row = playlistWindow->currentTrackIndex();
                    title = QFileInfo(playlistWindow->trackAt(qMax(0, row))).completeBaseName();
                }
                p.save();
                QFont font;
                font.setPixelSize(13);
                p.setFont(font);
                p.setPen(skinColor(c.get("colorband1")));
                p.drawText(r.adjusted(8, 8, -8, -8), Qt::AlignCenter | Qt::TextWrapAnywhere,
                           title.isEmpty() ? windowTitle() : title);
                p.restore();
                continue;
            }
            if (stopped) continue;
            for (int b = 0; b < 19; ++b) {
                const int h = qRound(spectrumData[b] * r.height());
                p.fillRect(r.x() + b * r.width() / 19, r.bottom() + 1 - h,
                           qMax(1, r.width() / 19 - 1), h, skinColor(c.get("colorband1")));
            }
        } else {
            const bool active = (a == "SHUFFLE" && shuffleOn) || (a == "REPEAT" && repeatOn) ||
                (a == "EQ_TOGGLE" && eqWindow->isEnabled()) || (a == "EQ_AUTO" && eqWindow->isAutoEnabled()) ||
                (a == "EQ" && (layout.hasEq ? layout.leftOpen : eqBtnOn)) ||
                (a == "PL" && (layout.hasPlaylist ? layout.rightOpen : plBtnOn));
            QString key = i == modernPressed ? "downimage" : i == modernHovered ? "hoverimage" : "";
            auto pix = modernSkin.getBitmap(c.get(key));
            if (pix.isNull() && active) pix = modernSkin.getBitmap(c.get("activeimage"));
            // Diablo II normally swaps the panel artwork from a skin script.
            if (pix.isNull() && active && a == "EQ" && c.get("image").toLower() == "eq.off")
                pix = modernSkin.getBitmap("eq.on");
            if (pix.isNull()) pix = modernSkin.getBitmap(c.get("image"));
            if (pix.isNull()) continue;
            if (c.id() == "seekbar" || c.id() == "volbar") {
                int w = c.id() == "seekbar" ? qRound(pix.width() * progress) : qRound(r.width() * volume / 255.);
                if (w > 0) p.drawPixmap(QRect(r.x(), r.y(), w, r.height()), pix, QRect(0, 0, qMin(w, pix.width()), pix.height()));
            } else p.drawPixmap(r, pix);
        }
    }
}
