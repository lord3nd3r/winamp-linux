// chiptune_player.cpp — Native chiptune and tracker playback
#include "chiptune_player.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QTimer>
#include <QAudioFormat>
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
#include <QAudioSink>
#include <QMediaDevices>
#else
#include <QAudioOutput>
#endif

#if defined(WINAMP_HAVE_OPENMPT)
#include <libopenmpt/libopenmpt.h>
#endif

#if defined(WINAMP_HAVE_GME)
#include <gme/gme.h>
#endif

#if defined(WINAMP_HAVE_SIDPLAYFP)
#include <sidplayfp/SidConfig.h>
#include <sidplayfp/SidInfo.h>
#include <sidplayfp/SidTune.h>
#include <sidplayfp/SidTuneInfo.h>
#include <sidplayfp/builders/residfp.h>
#include <sidplayfp/sidplayfp.h>
#endif

#if defined(WINAMP_HAVE_SIDPLAYFP)
#include <sidplayfp/sidversion.h>
// libsidplayfp 3.x dropped the buffer-filling play(), SidConfig::playback,
// SidInfo::maxsids() and ReSIDfpBuilder::create(n)/getStatus(). It renders with
// play(cycles) followed by mix().
#if defined(LIBSIDPLAYFP_VERSION_MAJ) && LIBSIDPLAYFP_VERSION_MAJ >= 3
#define WINAMP_SIDPLAYFP_V3 1
#endif
#endif

namespace Chiptune {

namespace {

const QStringList &openMptExtensions() {
    static const QStringList exts = {
        QStringLiteral("mod"), QStringLiteral("xm"), QStringLiteral("s3m"),
        QStringLiteral("it"), QStringLiteral("mptm"), QStringLiteral("stm"),
        QStringLiteral("mtm"), QStringLiteral("669"), QStringLiteral("med"),
        QStringLiteral("okt"), QStringLiteral("far"), QStringLiteral("ult"),
        QStringLiteral("amf"), QStringLiteral("dmf"), QStringLiteral("dsm"),
        QStringLiteral("mt2"), QStringLiteral("psm"), QStringLiteral("ptm"),
        QStringLiteral("umx"), QStringLiteral("mo3")
    };
    return exts;
}

const QStringList &gmeExtensions() {
    static const QStringList exts = {
        QStringLiteral("nsf"), QStringLiteral("nsfe"), QStringLiteral("spc"),
        QStringLiteral("gbs"), QStringLiteral("vgm"), QStringLiteral("vgz"),
        QStringLiteral("hes"), QStringLiteral("gym"), QStringLiteral("ay"),
        QStringLiteral("kss"), QStringLiteral("sap")
    };
    return exts;
}

const QStringList &sidExtensions() {
    static const QStringList exts = {
        QStringLiteral("sid"), QStringLiteral("psid"), QStringLiteral("rsid")
    };
    return exts;
}

QString cleanTrimmedUtf8(const char *s) {
    if (!s)
        return {};
    return QString::fromUtf8(s).trimmed();
}

#if defined(WINAMP_HAVE_SIDPLAYFP)
QByteArray loadOptionalRom(const QStringList &fileNames, int expectedSize) {
    const QStringList searchDirs = {
        QDir::homePath() + QStringLiteral("/.config/winamp/sid-roms"),
        QDir::homePath() + QStringLiteral("/.local/share/sidplayfp"),
        QStringLiteral("/usr/share/sidplayfp"),
        QStringLiteral("/usr/local/share/sidplayfp"),
        QStringLiteral("/usr/share/vice/C64")
    };
    for (const QString &dir : searchDirs) {
        for (const QString &name : fileNames) {
            QFile f(dir + QLatin1Char('/') + name);
            if (!f.exists() || f.size() != expectedSize)
                continue;
            if (f.open(QIODevice::ReadOnly)) {
                QByteArray data = f.read(expectedSize);
                if (data.size() == expectedSize)
                    return data;
            }
        }
    }
    return {};
}
#endif

} // namespace

bool hasOpenMptSupport() {
#if defined(WINAMP_HAVE_OPENMPT)
    return true;
#else
    return false;
#endif
}

bool hasGmeSupport() {
#if defined(WINAMP_HAVE_GME)
    return true;
#else
    return false;
#endif
}

bool hasSidSupport() {
#if defined(WINAMP_HAVE_SIDPLAYFP)
    return true;
#else
    return false;
#endif
}

bool hasAnySupport() {
    return hasOpenMptSupport() || hasGmeSupport() || hasSidSupport();
}

QStringList supportedExtensions() {
    QStringList out;
#if defined(WINAMP_HAVE_OPENMPT)
    out.append(openMptExtensions());
#endif
#if defined(WINAMP_HAVE_GME)
    out.append(gmeExtensions());
#endif
#if defined(WINAMP_HAVE_SIDPLAYFP)
    out.append(sidExtensions());
#endif
    return out;
}

QStringList supportedGlobFilters() {
    QStringList out;
    const QStringList exts = supportedExtensions();
    out.reserve(exts.size());
    for (const QString &ext : exts)
        out.append(QStringLiteral("*.") + ext);
    return out;
}

QString fileDialogFilterPatterns() {
    return supportedGlobFilters().join(QLatin1Char(' '));
}

QStringList supportedMimeTypes() {
    QStringList out;
#if defined(WINAMP_HAVE_OPENMPT)
    out << QStringLiteral("audio/x-mod")
        << QStringLiteral("audio/x-xm")
        << QStringLiteral("audio/x-s3m")
        << QStringLiteral("audio/x-it")
        << QStringLiteral("audio/x-stm")
        << QStringLiteral("audio/x-mo3");
#endif
#if defined(WINAMP_HAVE_GME)
    out << QStringLiteral("audio/x-nsf")
        << QStringLiteral("audio/x-spc")
        << QStringLiteral("audio/x-vgm");
#endif
#if defined(WINAMP_HAVE_SIDPLAYFP)
    out << QStringLiteral("audio/prs.sid")
        << QStringLiteral("audio/x-sid");
#endif
    return out;
}

Backend backendForPath(const QString &path) {
    if (path.isEmpty())
        return Backend::None;
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext.isEmpty())
        return Backend::None;
#if defined(WINAMP_HAVE_OPENMPT)
    if (openMptExtensions().contains(ext))
        return Backend::OpenMpt;
#endif
#if defined(WINAMP_HAVE_GME)
    if (gmeExtensions().contains(ext))
        return Backend::Gme;
#endif
#if defined(WINAMP_HAVE_SIDPLAYFP)
    if (sidExtensions().contains(ext))
        return Backend::Sid;
#endif
    return Backend::None;
}

bool isChiptuneFile(const QString &path) {
    return backendForPath(path) != Backend::None;
}

Metadata probeMetadata(const QString &path) {
    Metadata meta;
    const Backend backend = backendForPath(path);
    if (backend == Backend::None || !QFileInfo::exists(path))
        return meta;

    meta.backend = backend;
    meta.sampleRate = kSampleRate;
    meta.channels = kChannels;

#if defined(WINAMP_HAVE_OPENMPT)
    if (backend == Backend::OpenMpt) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return meta;
        const QByteArray bytes = file.readAll();
        if (bytes.isEmpty())
            return meta;
        openmpt_module *mod = openmpt_module_create_from_memory2(
            bytes.constData(), static_cast<size_t>(bytes.size()),
            &openmpt_log_func_silent, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
        if (!mod)
            return meta;

        auto getMetaStr = [mod](const char *key) -> QString {
            const char *val = openmpt_module_get_metadata(mod, key);
            if (!val)
                return {};
            QString s = QString::fromUtf8(val).trimmed();
            openmpt_free_string(val);
            return s;
        };

        meta.title = getMetaStr("title");
        meta.artist = getMetaStr("artist");
        meta.format = getMetaStr("type_long");
        if (meta.format.isEmpty())
            meta.format = getMetaStr("type").toUpper();
        const double durSec = openmpt_module_get_duration_seconds(mod);
        if (durSec > 0.0) {
            meta.durationMs = static_cast<qint64>(std::llround(durSec * 1000.0));
            meta.hasExactLength = true;
        }
        meta.subsongCount = std::max(1, static_cast<int>(openmpt_module_get_num_subsongs(mod)));
        meta.valid = true;
        openmpt_module_destroy(mod);
        return meta;
    }
#endif

#if defined(WINAMP_HAVE_GME)
    if (backend == Backend::Gme) {
        const QByteArray encoded = QFile::encodeName(path);
        Music_Emu *emu = nullptr;
        if (gme_open_file(encoded.constData(), &emu, gme_info_only) != nullptr || !emu)
            return meta;
        meta.subsongCount = std::max(1, gme_track_count(emu));
        gme_info_t *info = nullptr;
        if (gme_track_info(emu, &info, 0) == nullptr && info) {
            meta.title = cleanTrimmedUtf8(info->song);
            meta.artist = cleanTrimmedUtf8(info->author);
            meta.album = cleanTrimmedUtf8(info->game);
            if (meta.title.isEmpty())
                meta.title = meta.album;
            meta.format = cleanTrimmedUtf8(info->system);
            if (info->length > 0) {
                meta.durationMs = info->length;
                meta.hasExactLength = true;
            } else if (info->play_length > 0) {
                meta.durationMs = info->play_length;
                meta.hasExactLength = false;
            } else {
                meta.durationMs = kDefaultDurationMs;
                meta.hasExactLength = false;
            }
            gme_free_info(info);
        } else {
            meta.durationMs = kDefaultDurationMs;
        }
        if (meta.format.isEmpty())
            meta.format = QFileInfo(path).suffix().toUpper();
        meta.valid = true;
        gme_delete(emu);
        return meta;
    }
#endif

#if defined(WINAMP_HAVE_SIDPLAYFP)
    if (backend == Backend::Sid) {
        const QByteArray encoded = QFile::encodeName(path);
        SidTune tune(encoded.constData());
        if (!tune.getStatus())
            return meta;
        tune.selectSong(0);
        if (const SidTuneInfo *info = tune.getInfo()) {
            const unsigned int n = info->numberOfInfoStrings();
            if (n > 0)
                meta.title = cleanTrimmedUtf8(info->infoString(0));
            if (n > 1)
                meta.artist = cleanTrimmedUtf8(info->infoString(1));
            if (n > 2)
                meta.album = cleanTrimmedUtf8(info->infoString(2));
            meta.format = cleanTrimmedUtf8(info->formatString());
            meta.subsongCount = std::max(1, static_cast<int>(info->songs()));
        }
        if (meta.format.isEmpty())
            meta.format = QStringLiteral("Commodore 64 SID");
        meta.durationMs = kDefaultDurationMs;
        meta.hasExactLength = false;
        meta.valid = true;
        return meta;
    }
#endif

    return meta;
}

// ============================================================================
// Decoder
// ============================================================================

struct Decoder::Impl {
    Backend backend = Backend::None;
#if defined(WINAMP_HAVE_OPENMPT)
    openmpt_module *mod = nullptr;
#endif
#if defined(WINAMP_HAVE_GME)
    Music_Emu *emu = nullptr;
    std::vector<short> gmeScratch;
#endif
#if defined(WINAMP_HAVE_SIDPLAYFP)
    std::unique_ptr<sidplayfp> sidEngine;
    std::unique_ptr<ReSIDfpBuilder> sidBuilder;
    std::unique_ptr<SidTune> sidTune;
    QByteArray kernalRom;
    QByteArray basicRom;
    QByteArray chargenRom;
    std::vector<short> sidScratch;
#if defined(WINAMP_SIDPLAYFP_V3)
    std::vector<short> sidMixed;   // stereo samples mixed but not yet delivered
    size_t sidMixedPos = 0;
#endif
#endif

    void reset() {
#if defined(WINAMP_HAVE_OPENMPT)
        if (mod) {
            openmpt_module_destroy(mod);
            mod = nullptr;
        }
#endif
#if defined(WINAMP_HAVE_GME)
        if (emu) {
            gme_delete(emu);
            emu = nullptr;
        }
        gmeScratch.clear();
#endif
#if defined(WINAMP_HAVE_SIDPLAYFP)
        if (sidEngine) {
            sidEngine->load(nullptr);
            sidEngine.reset();
        }
        sidTune.reset();
        sidBuilder.reset();
        sidScratch.clear();
#if defined(WINAMP_SIDPLAYFP_V3)
        sidMixed.clear();
        sidMixedPos = 0;
#endif
#endif
        backend = Backend::None;
    }

    ~Impl() { reset(); }
};

Decoder::Decoder() : m_impl(std::make_unique<Impl>()) {}
Decoder::~Decoder() { close(); }

bool Decoder::isOpen() const {
    return m_impl && m_impl->backend != Backend::None;
}

void Decoder::setLoopDurationMs(qint64 durationMs, qint64 fadeMs) {
    m_loopDurationOverrideMs = std::max<qint64>(0, durationMs);
    m_fadeMs = std::max<qint64>(0, fadeMs);
    if (isOpen() && m_applyLoopFade && m_loopDurationOverrideMs > 0)
        m_durationMs = m_loopDurationOverrideMs;
}

bool Decoder::open(const QString &path, QString *errorOut) {
    close();
    const Backend backend = backendForPath(path);
    if (backend == Backend::None) {
        if (errorOut)
            *errorOut = QStringLiteral("Unsupported chiptune or tracker format.");
        return false;
    }
    if (!QFileInfo::exists(path)) {
        if (errorOut)
            *errorOut = QStringLiteral("File does not exist.");
        return false;
    }

#if defined(WINAMP_HAVE_OPENMPT)
    if (backend == Backend::OpenMpt) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            if (errorOut)
                *errorOut = QStringLiteral("Could not open module file.");
            return false;
        }
        const QByteArray bytes = file.readAll();
        if (bytes.isEmpty()) {
            if (errorOut)
                *errorOut = QStringLiteral("Module file is empty.");
            return false;
        }
        openmpt_module *mod = openmpt_module_create_from_memory2(
            bytes.constData(), static_cast<size_t>(bytes.size()),
            &openmpt_log_func_silent, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
        if (!mod) {
            if (errorOut)
                *errorOut = QStringLiteral("libopenmpt could not decode this module.");
            return false;
        }
        openmpt_module_set_repeat_count(mod, 0);

        auto getMetaStr = [mod](const char *key) -> QString {
            const char *val = openmpt_module_get_metadata(mod, key);
            if (!val)
                return {};
            QString s = QString::fromUtf8(val).trimmed();
            openmpt_free_string(val);
            return s;
        };

        m_impl->mod = mod;
        m_impl->backend = Backend::OpenMpt;
        m_meta = Metadata{};
        m_meta.valid = true;
        m_meta.backend = Backend::OpenMpt;
        m_meta.title = getMetaStr("title");
        m_meta.artist = getMetaStr("artist");
        m_meta.format = getMetaStr("type_long");
        if (m_meta.format.isEmpty())
            m_meta.format = getMetaStr("type").toUpper();
        const double durSec = openmpt_module_get_duration_seconds(mod);
        m_meta.durationMs = durSec > 0.0 ? static_cast<qint64>(std::llround(durSec * 1000.0)) : 0;
        m_meta.hasExactLength = m_meta.durationMs > 0;
        m_meta.subsongCount = std::max(1, static_cast<int>(openmpt_module_get_num_subsongs(mod)));
        m_durationMs = m_meta.durationMs;
        m_applyLoopFade = false;
        m_renderedFrames = 0;
        m_eof = false;
        return true;
    }
#endif

#if defined(WINAMP_HAVE_GME)
    if (backend == Backend::Gme) {
        const QByteArray encoded = QFile::encodeName(path);
        Music_Emu *emu = nullptr;
        const char *err = gme_open_file(encoded.constData(), &emu, kSampleRate);
        if (err != nullptr || !emu) {
            if (errorOut)
                *errorOut = err ? QString::fromUtf8(err) : QStringLiteral("libgme could not open file.");
            return false;
        }
        err = gme_start_track(emu, 0);
        if (err != nullptr) {
            if (errorOut)
                *errorOut = QString::fromUtf8(err);
            gme_delete(emu);
            return false;
        }

        m_impl->emu = emu;
        m_impl->backend = Backend::Gme;
        m_meta = Metadata{};
        m_meta.valid = true;
        m_meta.backend = Backend::Gme;
        m_meta.subsongCount = std::max(1, gme_track_count(emu));

        gme_info_t *info = nullptr;
        if (gme_track_info(emu, &info, 0) == nullptr && info) {
            m_meta.title = cleanTrimmedUtf8(info->song);
            m_meta.artist = cleanTrimmedUtf8(info->author);
            m_meta.album = cleanTrimmedUtf8(info->game);
            if (m_meta.title.isEmpty())
                m_meta.title = m_meta.album;
            m_meta.format = cleanTrimmedUtf8(info->system);
            if (info->length > 0) {
                m_meta.durationMs = info->length;
                m_meta.hasExactLength = true;
            } else if (info->play_length > 0) {
                m_meta.durationMs = info->play_length;
                m_meta.hasExactLength = false;
            } else {
                m_meta.durationMs = kDefaultDurationMs;
                m_meta.hasExactLength = false;
            }
            gme_free_info(info);
        } else {
            m_meta.durationMs = kDefaultDurationMs;
            m_meta.hasExactLength = false;
        }
        if (m_meta.format.isEmpty())
            m_meta.format = QFileInfo(path).suffix().toUpper();

        m_applyLoopFade = !m_meta.hasExactLength;
        m_durationMs = (m_applyLoopFade && m_loopDurationOverrideMs > 0)
            ? m_loopDurationOverrideMs
            : m_meta.durationMs;
        m_renderedFrames = 0;
        m_eof = false;
        return true;
    }
#endif

#if defined(WINAMP_HAVE_SIDPLAYFP)
    if (backend == Backend::Sid) {
        const QByteArray encoded = QFile::encodeName(path);
        auto tune = std::make_unique<SidTune>(encoded.constData());
        if (!tune->getStatus()) {
            if (errorOut)
                *errorOut = cleanTrimmedUtf8(tune->statusString());
            return false;
        }
        tune->selectSong(0);

        auto engine = std::make_unique<sidplayfp>();
        // Optional system C64 ROMs. Standard PSID tunes play ROM-free when absent.
        m_impl->kernalRom = loadOptionalRom(
            {QStringLiteral("kernal"), QStringLiteral("kernal.bin"), QStringLiteral("kernal-901227-03.bin")},
            8192);
        m_impl->basicRom = loadOptionalRom(
            {QStringLiteral("basic"), QStringLiteral("basic.bin"), QStringLiteral("basic-901226-01.bin")},
            8192);
        m_impl->chargenRom = loadOptionalRom(
            {QStringLiteral("chargen"), QStringLiteral("chargen.bin"), QStringLiteral("characters-901225-01.bin")},
            4096);
        engine->setRoms(
            m_impl->kernalRom.isEmpty() ? nullptr : reinterpret_cast<const uint8_t *>(m_impl->kernalRom.constData()),
            m_impl->basicRom.isEmpty() ? nullptr : reinterpret_cast<const uint8_t *>(m_impl->basicRom.constData()),
            m_impl->chargenRom.isEmpty() ? nullptr : reinterpret_cast<const uint8_t *>(m_impl->chargenRom.constData()));

        auto builder = std::make_unique<ReSIDfpBuilder>("WinampReSIDfp");
#if !defined(WINAMP_SIDPLAYFP_V3)
        const unsigned int maxSids = engine->info().maxsids();
        builder->create(maxSids > 0 ? maxSids : 2);
        if (!builder->getStatus()) {
            if (errorOut)
                *errorOut = cleanTrimmedUtf8(builder->error());
            return false;
        }
#endif

        SidConfig cfg;
        cfg.frequency = kSampleRate;
#if !defined(WINAMP_SIDPLAYFP_V3)
        cfg.playback = SidConfig::STEREO;
#endif
        cfg.samplingMethod = SidConfig::INTERPOLATE;
        cfg.sidEmulation = builder.get();
        if (!engine->config(cfg)) {
            if (errorOut)
                *errorOut = cleanTrimmedUtf8(engine->error());
            return false;
        }
        if (!engine->load(tune.get())) {
            if (errorOut)
                *errorOut = cleanTrimmedUtf8(engine->error());
            return false;
        }
#if defined(WINAMP_SIDPLAYFP_V3)
        engine->initMixer(true);
        m_impl->sidMixed.clear();
        m_impl->sidMixedPos = 0;
#endif

        m_meta = Metadata{};
        m_meta.valid = true;
        m_meta.backend = Backend::Sid;
        if (const SidTuneInfo *info = tune->getInfo()) {
            const unsigned int n = info->numberOfInfoStrings();
            if (n > 0)
                m_meta.title = cleanTrimmedUtf8(info->infoString(0));
            if (n > 1)
                m_meta.artist = cleanTrimmedUtf8(info->infoString(1));
            if (n > 2)
                m_meta.album = cleanTrimmedUtf8(info->infoString(2));
            m_meta.format = cleanTrimmedUtf8(info->formatString());
            m_meta.subsongCount = std::max(1, static_cast<int>(info->songs()));
        }
        if (m_meta.format.isEmpty())
            m_meta.format = QStringLiteral("Commodore 64 SID");
        m_meta.durationMs = kDefaultDurationMs;
        m_meta.hasExactLength = false;

        m_impl->sidBuilder = std::move(builder);
        m_impl->sidTune = std::move(tune);
        m_impl->sidEngine = std::move(engine);
        m_impl->backend = Backend::Sid;

        m_applyLoopFade = true;
        m_durationMs = m_loopDurationOverrideMs > 0 ? m_loopDurationOverrideMs : kDefaultDurationMs;
        m_renderedFrames = 0;
        m_eof = false;
        return true;
    }
#endif

    return false;
}

#if defined(WINAMP_HAVE_SIDPLAYFP)
// Renders up to sampleCount interleaved stereo 16-bit samples into out.
// Returns the number of samples produced (a multiple of kChannels).
uint_least32_t renderSidSamples(Decoder::Impl *impl, short *out, uint_least32_t sampleCount) {
#if defined(WINAMP_SIDPLAYFP_V3)
    uint_least32_t filled = 0;
    int guard = 0;
    while (filled < sampleCount && guard < 10000) {
        ++guard;
        if (impl->sidMixedPos >= impl->sidMixed.size()) {
            impl->sidMixed.clear();
            impl->sidMixedPos = 0;
            // ~5 ms of C64 cycles per emulation step.
            const int produced = impl->sidEngine->play(5000);
            if (produced <= 0)
                break;
            std::vector<short> mixed(static_cast<size_t>(produced) * kChannels * 2 + 64);
            const unsigned int n = impl->sidEngine->mix(mixed.data(), static_cast<unsigned int>(produced));
            if (n == 0)
                continue;
            mixed.resize(n);
            impl->sidMixed.swap(mixed);
        }
        const size_t avail = impl->sidMixed.size() - impl->sidMixedPos;
        const size_t want = std::min<size_t>(avail, sampleCount - filled);
        std::copy(impl->sidMixed.begin() + static_cast<std::ptrdiff_t>(impl->sidMixedPos),
                  impl->sidMixed.begin() + static_cast<std::ptrdiff_t>(impl->sidMixedPos + want),
                  out + filled);
        impl->sidMixedPos += want;
        filled += static_cast<uint_least32_t>(want);
    }
    return filled - (filled % kChannels);
#else
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif
    const uint_least32_t produced = impl->sidEngine->play(out, sampleCount);
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
    return produced;
#endif
}
#endif

void Decoder::close() {
    if (m_impl)
        m_impl->reset();
    m_meta = Metadata{};
    m_durationMs = 0;
    m_applyLoopFade = false;
    m_renderedFrames = 0;
    m_eof = false;
}

qint64 Decoder::positionMs() const {
    if (!isOpen())
        return 0;
    return (m_renderedFrames * 1000) / kSampleRate;
}

int Decoder::readFrames(float *interleavedOut, int maxFrames) {
    if (!isOpen() || m_eof || !interleavedOut || maxFrames <= 0)
        return 0;

    int framesToRead = maxFrames;
    qint64 limitFrames = 0;
    if (m_durationMs > 0 && (m_applyLoopFade || m_impl->backend == Backend::Gme)) {
        limitFrames = (m_durationMs * kSampleRate) / 1000;
        if (m_renderedFrames >= limitFrames) {
            m_eof = true;
            return 0;
        }
        const qint64 remaining = limitFrames - m_renderedFrames;
        if (remaining < framesToRead)
            framesToRead = static_cast<int>(remaining);
    }

    int rendered = 0;

#if defined(WINAMP_HAVE_OPENMPT)
    if (m_impl->backend == Backend::OpenMpt && m_impl->mod) {
        const size_t n = openmpt_module_read_interleaved_float_stereo(
            m_impl->mod, kSampleRate, static_cast<size_t>(framesToRead), interleavedOut);
        rendered = static_cast<int>(n);
        if (rendered == 0)
            m_eof = true;
    }
#endif

#if defined(WINAMP_HAVE_GME)
    if (m_impl->backend == Backend::Gme && m_impl->emu) {
        if (gme_track_ended(m_impl->emu)) {
            m_eof = true;
            return 0;
        }
        const size_t sampleCount = static_cast<size_t>(framesToRead) * kChannels;
        if (m_impl->gmeScratch.size() < sampleCount)
            m_impl->gmeScratch.resize(sampleCount);
        if (gme_play(m_impl->emu, static_cast<int>(sampleCount), m_impl->gmeScratch.data()) != nullptr) {
            m_eof = true;
            return 0;
        }
        constexpr float kScale = 1.0f / 32768.0f;
        for (size_t i = 0; i < sampleCount; ++i)
            interleavedOut[i] = static_cast<float>(m_impl->gmeScratch[i]) * kScale;
        rendered = framesToRead;
        if (gme_track_ended(m_impl->emu))
            m_eof = true;
    }
#endif

#if defined(WINAMP_HAVE_SIDPLAYFP)
    if (m_impl->backend == Backend::Sid && m_impl->sidEngine) {
        const size_t sampleCount = static_cast<size_t>(framesToRead) * kChannels;
        if (m_impl->sidScratch.size() < sampleCount)
            m_impl->sidScratch.resize(sampleCount);
        const uint_least32_t produced = renderSidSamples(
            m_impl.get(), m_impl->sidScratch.data(), static_cast<uint_least32_t>(sampleCount));
        rendered = static_cast<int>(produced / kChannels);
        constexpr float kScale = 1.0f / 32768.0f;
        const size_t actualSamples = static_cast<size_t>(rendered) * kChannels;
        for (size_t i = 0; i < actualSamples; ++i)
            interleavedOut[i] = static_cast<float>(m_impl->sidScratch[i]) * kScale;
        if (rendered == 0)
            m_eof = true;
    }
#endif

    // Apply smooth fade-out near the end of looping chiptunes.
    if (rendered > 0 && m_applyLoopFade && limitFrames > 0 && m_fadeMs > 0) {
        const qint64 fadeFrames = std::min(limitFrames, (m_fadeMs * kSampleRate) / 1000);
        const qint64 fadeStart = limitFrames - fadeFrames;
        if (fadeFrames > 0 && m_renderedFrames + rendered > fadeStart) {
            for (int i = 0; i < rendered; ++i) {
                const qint64 framePos = m_renderedFrames + i;
                if (framePos >= fadeStart) {
                    const float t = static_cast<float>(limitFrames - framePos) / static_cast<float>(fadeFrames);
                    const float gain = std::clamp(t, 0.0f, 1.0f);
                    interleavedOut[i * 2] *= gain;
                    interleavedOut[i * 2 + 1] *= gain;
                }
            }
        }
    }

    m_renderedFrames += rendered;
    if (limitFrames > 0 && m_renderedFrames >= limitFrames)
        m_eof = true;
    return rendered;
}

bool Decoder::seekMs(qint64 targetMs) {
    if (!isOpen())
        return false;
    qint64 clampedMs = std::max<qint64>(0, targetMs);
    if (m_durationMs > 0 && clampedMs > m_durationMs)
        clampedMs = m_durationMs;

#if defined(WINAMP_HAVE_OPENMPT)
    if (m_impl->backend == Backend::OpenMpt && m_impl->mod) {
        const double actualSec = openmpt_module_set_position_seconds(
            m_impl->mod, static_cast<double>(clampedMs) / 1000.0);
        m_renderedFrames = static_cast<qint64>(std::llround(actualSec * kSampleRate));
        m_eof = false;
        return true;
    }
#endif

#if defined(WINAMP_HAVE_GME)
    if (m_impl->backend == Backend::Gme && m_impl->emu) {
        if (gme_seek(m_impl->emu, static_cast<int>(clampedMs)) != nullptr)
            return false;
        m_renderedFrames = (clampedMs * kSampleRate) / 1000;
        m_eof = false;
        return true;
    }
#endif

#if defined(WINAMP_HAVE_SIDPLAYFP)
    if (m_impl->backend == Backend::Sid && m_impl->sidEngine && m_impl->sidTune) {
        const qint64 targetFrames = (clampedMs * kSampleRate) / 1000;
        if (targetFrames < m_renderedFrames) {
            if (!m_impl->sidEngine->load(m_impl->sidTune.get()))
                return false;
#if defined(WINAMP_SIDPLAYFP_V3)
            m_impl->sidEngine->initMixer(true);
            m_impl->sidMixed.clear();
            m_impl->sidMixedPos = 0;
#endif
            m_renderedFrames = 0;
        }
        qint64 toSkip = targetFrames - m_renderedFrames;
        constexpr int kSkipChunkFrames = 4096;
        if (m_impl->sidScratch.size() < static_cast<size_t>(kSkipChunkFrames * kChannels))
            m_impl->sidScratch.resize(static_cast<size_t>(kSkipChunkFrames * kChannels));
        while (toSkip > 0) {
            const int chunk = static_cast<int>(std::min<qint64>(toSkip, kSkipChunkFrames));
            const uint_least32_t produced = renderSidSamples(
                m_impl.get(), m_impl->sidScratch.data(), static_cast<uint_least32_t>(chunk * kChannels));
            const int gotFrames = static_cast<int>(produced / kChannels);
            if (gotFrames <= 0)
                break;
            m_renderedFrames += gotFrames;
            toSkip -= gotFrames;
        }
        m_eof = false;
        return true;
    }
#endif

    return false;
}



// ============================================================================
// Player
// ============================================================================

Player::Player(QObject *parent) : QObject(parent) {
    m_pumpTimer = new QTimer(this);
    m_pumpTimer->setInterval(15);
    connect(m_pumpTimer, &QTimer::timeout, this, &Player::pumpAudio);
}

Player::~Player() {
    unload();
}

void Player::setState(PlaybackState state) {
    if (m_state == state)
        return;
    m_state = state;
    emit playStateChanged(m_state);
}

bool Player::load(const QString &path, QString *errorOut) {
    unload();
    QString err;
    if (!m_decoder.open(path, &err)) {
        if (errorOut)
            *errorOut = err;
        emit errorOccurred(err);
        return false;
    }
    m_path = path;
    m_drainingEof = false;
    m_lastReportedPosMs = 0;
    emit durationChanged(m_decoder.durationMs());
    emit positionChanged(0);
    return true;
}

bool Player::ensureAudioOutput(QString *errorOut) {
    if (m_audioSink && m_audioDevice)
        return true;
    destroyAudioOutput();

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    QAudioFormat fmt;
    fmt.setSampleRate(kSampleRate);
    fmt.setChannelCount(kChannels);
    fmt.setSampleFormat(QAudioFormat::Float);
    const QAudioDevice dev = QMediaDevices::defaultAudioOutput();
    if (dev.isNull()) {
        if (errorOut)
            *errorOut = QStringLiteral("No audio output device available.");
        return false;
    }
    m_audioSink = new QAudioSink(dev, fmt, this);
    // ~150 ms buffer for glitch-free playback and responsive pause/seek.
    m_audioSink->setBufferSize(kSampleRate * kChannels * static_cast<int>(sizeof(float)) * 3 / 20);
    m_audioDevice = m_audioSink->start();
#else
    QAudioFormat fmt;
    fmt.setSampleRate(kSampleRate);
    fmt.setChannelCount(kChannels);
    fmt.setSampleSize(16);
    fmt.setCodec(QStringLiteral("audio/pcm"));
    fmt.setByteOrder(QAudioFormat::LittleEndian);
    fmt.setSampleType(QAudioFormat::SignedInt);
    m_audioSink = new QAudioOutput(fmt, this);
    m_audioSink->setBufferSize(kSampleRate * kChannels * static_cast<int>(sizeof(qint16)) * 3 / 20);
    m_audioDevice = m_audioSink->start();
#endif

    if (!m_audioDevice || m_audioSink->state() == QAudio::StoppedState) {
        destroyAudioOutput();
        if (errorOut)
            *errorOut = QStringLiteral("Failed to start audio output.");
        return false;
    }
    return true;
}

void Player::destroyAudioOutput() {
    if (m_audioSink) {
        m_audioSink->stop();
        delete m_audioSink;
        m_audioSink = nullptr;
    }
    m_audioDevice = nullptr;
    m_pendingBytes.clear();
}

void Player::play() {
    if (!m_decoder.isOpen())
        return;
    if (m_state == QMediaPlayer::PlayingState)
        return;
    if (m_state == QMediaPlayer::PausedState && m_audioSink && m_audioDevice) {
        m_audioSink->resume();
        m_pumpTimer->start();
        setState(QMediaPlayer::PlayingState);
        return;
    }

    QString err;
    if (!ensureAudioOutput(&err)) {
        emit errorOccurred(err);
        return;
    }
    m_drainingEof = false;
    setState(QMediaPlayer::PlayingState);
    pumpAudio();
    if (m_state == QMediaPlayer::PlayingState)
        m_pumpTimer->start();
}

void Player::pause() {
    if (m_state != QMediaPlayer::PlayingState)
        return;
    m_pumpTimer->stop();
    if (m_audioSink)
        m_audioSink->suspend();
    setState(QMediaPlayer::PausedState);
}

void Player::stop() {
    m_pumpTimer->stop();
    destroyAudioOutput();
    m_drainingEof = false;
    if (m_decoder.isOpen())
        m_decoder.seekMs(0);
    m_lastReportedPosMs = 0;
    setState(QMediaPlayer::StoppedState);
    emit positionChanged(0);
}

void Player::unload() {
    m_pumpTimer->stop();
    destroyAudioOutput();
    m_decoder.close();
    m_path.clear();
    m_drainingEof = false;
    m_lastReportedPosMs = -1;
    setState(QMediaPlayer::StoppedState);
}

bool Player::seek(qint64 positionMs) {
    if (!m_decoder.isOpen())
        return false;
    const bool wasPlaying = (m_state == QMediaPlayer::PlayingState);
    m_pendingBytes.clear();
    m_drainingEof = false;
    if (m_audioSink)
        m_audioSink->reset();
    if (!m_decoder.seekMs(positionMs))
        return false;
    const qint64 pos = m_decoder.positionMs();
    m_lastReportedPosMs = pos;
    emit positionChanged(pos);
    if (wasPlaying) {
        destroyAudioOutput();
        if (ensureAudioOutput()) {
            pumpAudio();
            if (m_state == QMediaPlayer::PlayingState)
                m_pumpTimer->start();
        }
    }
    return true;
}

void Player::pumpAudio() {
    if (m_state != QMediaPlayer::PlayingState || !m_audioSink || !m_audioDevice)
        return;

    constexpr int kChunkFrames = 1024;
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    constexpr int kBytesPerFrame = kChannels * static_cast<int>(sizeof(float));
#else
    constexpr int kBytesPerFrame = kChannels * static_cast<int>(sizeof(qint16));
#endif
    constexpr int kChunkBytes = kChunkFrames * kBytesPerFrame;

    // Flush any leftover bytes from a previous short write first.
    if (!m_pendingBytes.isEmpty()) {
        const qint64 freeBytes = m_audioSink->bytesFree();
        if (freeBytes <= 0)
            return;
        const qint64 toWrite = std::min<qint64>(freeBytes, m_pendingBytes.size());
        const qint64 written = m_audioDevice->write(m_pendingBytes.constData(), toWrite);
        if (written > 0)
            m_pendingBytes.remove(0, static_cast<int>(written));
        if (!m_pendingBytes.isEmpty())
            return;
    }

    if (m_drainingEof) {
        if (m_audioSink->bytesFree() >= m_audioSink->bufferSize() - kChunkBytes) {
            m_pumpTimer->stop();
            destroyAudioOutput();
            m_drainingEof = false;
            setState(QMediaPlayer::StoppedState);
            emit trackFinished();
        }
        return;
    }

    if (m_floatBuf.size() < kChunkFrames * kChannels)
        m_floatBuf.resize(kChunkFrames * kChannels);

    int iterations = 0;
    while (m_audioSink->bytesFree() >= kChunkBytes && iterations < 8) {
        ++iterations;
        const int frames = m_decoder.readFrames(m_floatBuf.data(), kChunkFrames);
        if (frames <= 0) {
            m_drainingEof = true;
            if (m_audioSink->bytesFree() >= m_audioSink->bufferSize() - kChunkBytes) {
                m_pumpTimer->stop();
                destroyAudioOutput();
                m_drainingEof = false;
                setState(QMediaPlayer::StoppedState);
                emit trackFinished();
            }
            return;
        }

        if (pcmProcessor)
            pcmProcessor(m_floatBuf.data(), frames, kSampleRate);

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
        const char *rawPtr = reinterpret_cast<const char *>(m_floatBuf.constData());
        const qint64 rawLen = static_cast<qint64>(frames) * kBytesPerFrame;
        const qint64 written = m_audioDevice->write(rawPtr, rawLen);
        if (written < 0)
            break;
        if (written < rawLen) {
            m_pendingBytes.append(rawPtr + written, static_cast<int>(rawLen - written));
            break;
        }
#else
        QByteArray pcm16(frames * kBytesPerFrame, Qt::Uninitialized);
        auto *dst = reinterpret_cast<qint16 *>(pcm16.data());
        const int totalSamples = frames * kChannels;
        for (int i = 0; i < totalSamples; ++i) {
            const float s = std::clamp(m_floatBuf[i], -1.0f, 1.0f);
            dst[i] = static_cast<qint16>(std::lrintf(s * 32767.0f));
        }
        const qint64 written = m_audioDevice->write(pcm16.constData(), pcm16.size());
        if (written < 0)
            break;
        if (written < pcm16.size()) {
            m_pendingBytes.append(pcm16.constData() + written, static_cast<int>(pcm16.size() - written));
            break;
        }
#endif
    }

    const qint64 posMs = m_decoder.positionMs();
    if (posMs != m_lastReportedPosMs) {
        m_lastReportedPosMs = posMs;
        emit positionChanged(posMs);
    }
}

} // namespace Chiptune

