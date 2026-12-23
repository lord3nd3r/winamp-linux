#pragma once

#include "avs_protocol.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QProcess>
#include <QWidget>
#include <memory>
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
#include <QAudioBuffer>
#endif

// Each helper accepts one stereo waveform and returns one native RGB32 frame.
// Keep at most one request outstanding so rendering never queues up behind audio.
class InlineAvs {
public:
    explicit InlineAvs(QWidget *owner) : widget(owner) {}
    ~InlineAvs() { stop(); }

    bool enabled() const { return active; }
    const QImage &frame() const { return pixels; }

    void setEnabled(bool enable) {
        if (active == enable) return;
        stop();
        active = enable;
    }

    void nextPreset() {
        stop();
        index = (index + 1) % presets.size();
    }

    void stop() {
        if (process) {
            process->disconnect(widget);
            process->kill();
            process->waitForFinished(100);
            process.reset();
        }
        pixels = {};
        pending = false;
        sent.invalidate();
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    void feed(const QAudioBuffer &buffer) {
        if (!active || !buffer.isValid()) return;
        if (pending) {
            if (sent.elapsed() > 2000) setEnabled(false);
            return;
        }
        if (sent.isValid() && sent.elapsed() < 28) return;
        if (!process) start();
        if (!process || process->state() != QProcess::Running) return;

        const auto fmt = buffer.format();
        const int stride = fmt.bytesPerFrame();
        const int frames = qMin(Avs::samples, buffer.frameCount());
        if (stride <= 0 || frames <= 0 || fmt.sampleRate() <= 0) return;
        const char *data = buffer.constData<char>() + (buffer.frameCount() - frames) * stride;
        const int right = fmt.channelCount() > 1 ? fmt.bytesPerSample() : 0;
        Avs::Wave wave{};
        wave.rate = fmt.sampleRate();
        for (int i = 0; i < frames; ++i, data += stride) {
            wave.left[i] = fmt.normalizedSampleValue(data);
            wave.right[i] = fmt.normalizedSampleValue(data + right);
        }
        sent.start();
        pending = true;
        if (process->write(reinterpret_cast<const char *>(&wave), sizeof wave) != sizeof wave)
            setEnabled(false);
    }
#endif

private:
    void start() {
        const QString bin = QCoreApplication::applicationDirPath();
        QString dir = bin + "/avs";
        if (!QFileInfo(dir + "/winamp-avs").isExecutable())
            dir = bin + "/../libexec/winamp/avs";
        if (!QFileInfo(dir + "/winamp-avs").isExecutable() || !QFileInfo(dir + "/" + presets.at(index)).isFile()) {
            active = false;
            return;
        }
        process = std::make_unique<QProcess>();
        auto *child = process.get();
        child->setWorkingDirectory(dir);
        child->setStandardErrorFile(QProcess::nullDevice());
        QObject::connect(child, &QProcess::readyReadStandardOutput, widget, [this, child]() {
            if (child->bytesAvailable() < Avs::frameBytes) return;
            if (pixels.isNull()) pixels = QImage(Avs::width, Avs::height, QImage::Format_RGB32);
            child->read(reinterpret_cast<char *>(pixels.bits()), Avs::frameBytes);
            pending = false;
            widget->update();
        });
        auto fallback = [this]() {
            active = false;
            pending = false;
            pixels = {};
            widget->update();
        };
        QObject::connect(child, &QProcess::errorOccurred, widget, fallback);
        QObject::connect(child, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         widget, fallback);
        child->start(dir + "/winamp-avs", QStringList{presets.at(index)});
    }

    const QStringList presets{"default.avs", "waves.avs", "scope.avs", "joy.avs"};
    int index = 0;
    QWidget *widget;
    std::unique_ptr<QProcess> process;
    QImage pixels;
    QElapsedTimer sent;
    bool active = false;
    bool pending = false;
};
