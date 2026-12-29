#include "gvfg_source.h"

#include <gvfg_debug.h>
#include <gvfg_playback.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

namespace
{
QString gvfgEventName(int type)
{
    switch (type)
    {
    case GVFG_EVENT_VIDEO_FORMAT_CHANGED:
        return QStringLiteral("VIDEO_FORMAT_CHANGED");
    case GVFG_EVENT_VIDEO_INPUT_PLUGIN:
        return QStringLiteral("VIDEO_INPUT_PLUGIN");
    case GVFG_EVENT_VIDEO_INPUT_UNPLUG:
        return QStringLiteral("VIDEO_INPUT_UNPLUG");
    default:
        return QStringLiteral("UNKNOWN");
    }
}

bool frameHasRows(const gvfg_frame_t &frame, int minRowBytes)
{
    if (!frame.data || frame.width <= 0 || frame.height <= 0 ||
        frame.row_stride_bytes < minRowBytes || minRowBytes <= 0)
        return false;
    const uint64_t required = static_cast<uint64_t>(frame.row_stride_bytes) *
                                  static_cast<uint64_t>(frame.height - 1) +
                              static_cast<uint64_t>(minRowBytes);
    return frame.data_size >= required;
}

QImage convertFrameToImage(const gvfg_frame_t &frame)
{
    if (frame.pixel_format != GVFG_PIXFMT_YUY2 &&
        frame.pixel_format != GVFG_PIXFMT_Y210)
        return QImage();

    QImage image(frame.width, frame.height, QImage::Format_ARGB32);
    if (image.isNull())
        return QImage();

    return gvfg_gpu_convert_to_bgra8(&frame,
                                     image.bits(),
                                     static_cast<uint64_t>(image.sizeInBytes()),
                                     image.bytesPerLine()) == GVFG_OK
               ? image
               : QImage();
}

QImage frameToImage(const gvfg_frame_t &frame)
{
    if (!frame.data || frame.width <= 0 || frame.height <= 0)
        return QImage();

    return convertFrameToImage(frame);
}

QString osdSizeError(const GvfgSource::OsdPlacement &placement)
{
    return QStringLiteral("OSD text box %1 x %2 is larger than frame %3 x %4. Reduce the font size or shorten the text.")
        .arg(placement.textSize.width()).arg(placement.textSize.height())
        .arg(placement.frameSize.width()).arg(placement.frameSize.height());
}

}

QString gvfgErrorMessage(const char *apiName, gvfg_status_t status,
                         gvfg_handle handle, int channel = GVFG_CHANNEL_0);

GvfgSource::GvfgSource(QObject *parent)
    : QObject(parent)
{
    // Frame geometry may be reported by readLoop(); settings and SDK updates
    // stay on this object's GUI thread, never on the acquisition thread.
    connect(this, &GvfgSource::osdFrameSizeChanged,
            this, &GvfgSource::adjustOsdForFrameSize, Qt::QueuedConnection);
}

GvfgSource::~GvfgSource()
{
    close();
}

QStringList GvfgSource::enumerateDevices()
{
    gvfg_device_info_t devices[GVFG_MAX_DEVICES] = {};
    for (gvfg_device_info_t &device : devices)
        device.struct_size = sizeof(gvfg_device_info_t);
    const int n = gvfg_enumerate_devices(devices, GVFG_MAX_DEVICES);
    QStringList names;
    for (int i = 0; i < n; ++i)
    {
        const QString name = QString::fromUtf8(devices[i].name);
        names << (name.isEmpty() ? QStringLiteral("GVFG Capture") : name);
    }
    return names;
}

bool GvfgSource::open(int deviceIndex, bool zeroCopyEnabled)
{
    const int requestedIndex = std::max(0, deviceIndex);
    if (handle_ && openedDeviceIndex_ == requestedIndex && zeroCopyEnabled_ == zeroCopyEnabled)
        return true;
    close();

    gvfg_status_t st = gvfg_create(&handle_);
    if (st != GVFG_OK || !handle_)
    {
        emit errorOccurred(gvfgErrorMessage("gvfg_create", st, handle_));
        handle_ = nullptr;
        return false;
    }

    st = gvfg_set_channel_zero_copy_enabled(handle_, GVFG_CHANNEL_0, zeroCopyEnabled ? 1 : 0);
    if (st != GVFG_OK)
    {
        emit errorOccurred(gvfgErrorMessage(
            "gvfg_set_channel_zero_copy_enabled", st, handle_));
        close();
        return false;
    }

    st = gvfg_open_channel(handle_, requestedIndex, GVFG_CHANNEL_0);
    if (st != GVFG_OK)
    {
        emit errorOccurred(gvfgErrorMessage("gvfg_open_channel", st, handle_));
        close();
        return false;
    }

    openedDeviceIndex_ = requestedIndex;
    zeroCopyEnabled_ = zeroCopyEnabled;
    refreshSignalStatus();
    return true;
}

bool GvfgSource::osdPlacement(const QString &text, const QString &fontFamily, uint32_t fontSizePx,
                              OsdPlacement *placement, QString *error) const
{
    if (error)
        error->clear();
    if (!placement)
        return false;
    *placement = {};
    if (text.isEmpty() || text.size() > GVFG_OSD_MAX_TEXT_CHARACTERS || fontSizePx == 0)
    {
        if (error)
            *error = QStringLiteral("OSD requires 1 to %1 printable ASCII characters and a non-zero font size.")
                         .arg(GVFG_OSD_MAX_TEXT_CHARACTERS);
        return false;
    }
    for (const QChar character : text)
    {
        if (character.unicode() < 0x20 || character.unicode() > 0x7e)
        {
            if (error)
                *error = QStringLiteral("OSD text must contain only printable English ASCII characters.");
            return false;
        }
    }

    const QByteArray ascii = text.toLatin1();
    uint32_t width = 0;
    uint32_t height = 0;
    const QByteArray family = fontFamily.toUtf8();
    gvfg_channel_osd_config_t config{};
    config.text = ascii.constData();
    config.font_family = family.constData();
    config.font_size_px = fontSizePx;
    const gvfg_status_t status = gvfg_measure_osd_text(&config, &width, &height);
    if (status != GVFG_OK || width > static_cast<uint32_t>((std::numeric_limits<int>::max)()) ||
        height > static_cast<uint32_t>((std::numeric_limits<int>::max)()))
    {
        if (error)
            *error = status == GVFG_OK ? QStringLiteral("OSD text dimensions are too large.")
                                      : gvfgErrorMessage("gvfg_measure_osd_text", status, nullptr);
        return false;
    }
    placement->textSize = QSize(static_cast<int>(width), static_cast<int>(height));
    const auto signal = signalStatus();
    if (signal.connected && signal.width > 0 && signal.height > 0)
        placement->frameSize = QSize(signal.width, signal.height);
    return true;
}

bool GvfgSource::normalizeOsdSettings(OsdSettings &settings, OsdPlacement *placement,
                                     QString *error) const
{
    if (!osdPlacement(QString::fromLatin1(settings.text), QString::fromUtf8(settings.fontFamily), settings.fontSizePx, placement, error))
        return false;
    settings.textWidth = static_cast<uint32_t>(placement->textSize.width());
    settings.textHeight = static_cast<uint32_t>(placement->textSize.height());
    settings.x = std::max(0, settings.x);
    settings.y = std::max(0, settings.y);
    if (placement->frameKnown() && placement->fits())
    {
        settings.x = std::min(settings.x, placement->frameSize.width() - placement->textSize.width());
        settings.y = std::min(settings.y, placement->frameSize.height() - placement->textSize.height());
    }
    return true;
}

bool GvfgSource::setOsd(uint32_t index, const QString &text, const QString &fontFamily, int x, int y,
                        uint32_t fontSizePx, uint32_t colorRgb, QString *error)
{
    if (index >= osdSettings_.size())
        return false;
    OsdSettings settings;
    settings.text = text.toLatin1();
    settings.fontFamily = fontFamily.toUtf8();
    settings.x = x;
    settings.y = y;
    settings.fontSizePx = fontSizePx;
    settings.colorRgb = colorRgb & 0x00ffffffu;
    // Validate the original QString before converting: Latin-1 replacement of
    // a non-ASCII character must not accidentally turn it into valid OSD text.
    OsdPlacement placement;
    if (!osdPlacement(text, fontFamily, fontSizePx, &placement, error))
        return false;
    if (!placement.fits())
    {
        if (error)
            *error = osdSizeError(placement);
        return false;
    }
    settings.textWidth = static_cast<uint32_t>(placement.textSize.width());
    settings.textHeight = static_cast<uint32_t>(placement.textSize.height());
    settings.x = std::max(0, settings.x);
    settings.y = std::max(0, settings.y);
    if (placement.frameKnown())
    {
        settings.x = std::min(settings.x, placement.frameSize.width() - placement.textSize.width());
        settings.y = std::min(settings.y, placement.frameSize.height() - placement.textSize.height());
    }
    if (handle_)
    {
        const gvfg_status_t status = applyOsdSettings(index, settings);
        if (status != GVFG_OK)
        {
            if (error)
                *error = gvfgErrorMessage("gvfg_set_channel_osd", status, handle_);
            return false;
        }
    }
    osdSettings_[index] = std::move(settings);
    updateOsdDiagnostics();
    osdSizeWarning_.clear();
    return true;
}

void GvfgSource::reportOsdSizeWarning(const OsdPlacement &placement)
{
    const QString warning = placement.fits() ? QString()
        : osdSizeError(placement) + QStringLiteral(" OSD is temporarily skipped; capture continues.");
    if (warning == osdSizeWarning_)
        return;
    osdSizeWarning_ = warning;
    if (!warning.isEmpty())
        emit errorOccurred(warning);
}

void GvfgSource::adjustOsdForFrameSize()
{
    if (!handle_)
        return;
    for (uint32_t index = 0; index < osdSettings_.size(); ++index)
    {
        if (!osdSettings_[index])
            continue;
        auto settings = *osdSettings_[index];
        OsdPlacement placement;
        QString error;
        if (!normalizeOsdSettings(settings, &placement, &error))
        {
            emit errorOccurred(error);
            continue;
        }
        if (!placement.frameKnown())
            continue;
        reportOsdSizeWarning(placement);
        if (settings.visible &&
            (settings.x != osdSettings_[index]->x || settings.y != osdSettings_[index]->y))
        {
            const auto status = applyOsdSettings(index, settings);
            if (status != GVFG_OK)
            {
                emit errorOccurred(gvfgErrorMessage("gvfg_set_channel_osd", status, handle_));
                continue;
            }
        }
        osdSettings_[index] = std::move(settings);
    }
    updateOsdDiagnostics();
}

gvfg_status_t GvfgSource::applyOsdSettings(uint32_t index, const OsdSettings &settings)
{
    gvfg_channel_osd_config_t config{};
    config.text = settings.text.constData();
    config.font_family = settings.fontFamily.constData();
    config.x = settings.x;
    config.y = settings.y;
    config.font_size_px = settings.fontSizePx;
    config.color_rgb = settings.colorRgb;
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
    auto status = gvfg_set_channel_osd(handle_, GVFG_CHANNEL_0, index, &config);
    if (status == GVFG_OK && !settings.visible)
        status = gvfg_set_channel_osd_visible(handle_, GVFG_CHANNEL_0, index, 0);
    if (status == GVFG_OK)
        storeOsdDiagnostic(index, &settings);
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
    return status;
}

void GvfgSource::updateOsdDiagnostics()
{
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
    for (uint32_t index = 0; index < osdSettings_.size(); ++index)
        storeOsdDiagnostic(index, osdSettings_[index] ? &*osdSettings_[index] : nullptr);
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
}

void GvfgSource::storeOsdDiagnostic(uint32_t index, const OsdSettings *settings)
{
    auto &diagnostic = osdDiagnostics_[index];
    diagnostic.configured.store(settings != nullptr, std::memory_order_relaxed);
    diagnostic.visible.store(settings && settings->visible, std::memory_order_relaxed);
    diagnostic.ink.store(settings && std::any_of(settings->text.cbegin(), settings->text.cend(),
        [](char ch) { return ch != ' '; }), std::memory_order_relaxed);
    diagnostic.width.store(settings ? settings->textWidth : 0, std::memory_order_relaxed);
    diagnostic.height.store(settings ? settings->textHeight : 0, std::memory_order_relaxed);
}

bool GvfgSource::setOsdVisible(uint32_t index, bool visible, QString *error)
{
    if (error) error->clear();
    if (index >= osdSettings_.size() || !osdSettings_[index])
    {
        if (error) *error = QStringLiteral("Apply this OSD before showing or hiding it.");
        return false;
    }
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
    const auto status = handle_ ? gvfg_set_channel_osd_visible(handle_, GVFG_CHANNEL_0, index, visible ? 1 : 0) : GVFG_OK;
    if (status == GVFG_OK)
    {
        osdSettings_[index]->visible = visible;
        storeOsdDiagnostic(index, &*osdSettings_[index]);
    }
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
    if (status != GVFG_OK)
    {
        if (error) *error = gvfgErrorMessage("gvfg_set_channel_osd_visible", status, handle_);
        return false;
    }
    updateOsdDiagnostics();
    return true;
}

bool GvfgSource::clearOsd(uint32_t index, QString *error)
{
    if (error) error->clear();
    if (index >= osdSettings_.size())
        return false;
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
    const auto status = handle_ ? gvfg_clear_channel_osd(handle_, GVFG_CHANNEL_0, index) : GVFG_OK;
    if (status == GVFG_OK)
    {
        osdSettings_[index].reset();
        storeOsdDiagnostic(index, nullptr);
    }
    osdDiagnosticEpoch_.fetch_add(1, std::memory_order_acq_rel);
    if (status != GVFG_OK)
    {
        if (error) *error = gvfgErrorMessage("gvfg_clear_channel_osd", status, handle_);
        return false;
    }
    updateOsdDiagnostics();
    osdSizeWarning_.clear();
    return true;
}

QString gvfgErrorMessage(const char *apiName, gvfg_status_t status,
                         gvfg_handle handle, int channel)
{
    QString message = QStringLiteral("%1 failed: %2")
                          .arg(QString::fromLatin1(apiName),
                               QString::fromUtf8(gvfg_strerror(status)));
    if (status < 0 && handle)
    {
        char detail[512] = {};
        if (gvfg_get_channel_last_sdk_error_detail(
                handle, channel, detail, sizeof(detail)) == GVFG_OK &&
            detail[0] != '\0')
            message += QStringLiteral(" | %1").arg(QString::fromUtf8(detail));
    }
    return message;
}

void GvfgSource::close()
{
    stop();
    for (auto &diagnostic : osdDiagnostics_)
        diagnostic.configured.store(false, std::memory_order_relaxed);
    if (handle_)
    {
        gvfg_destroy(handle_);
        handle_ = nullptr;
    }
    openedDeviceIndex_ = -1;
    zeroCopyEnabled_ = false;
    cacheSignalStatus({});
}

bool GvfgSource::start(void *previewHwnd, int deviceIndex,
                       bool zeroCopyEnabled, bool audioEnabled, bool syncEnabled)
{
    stop();
    if (!open(deviceIndex, zeroCopyEnabled))
        return false;
    // open() may reuse an existing channel; do not validate pending OSD
    // against a signal size cached by an earlier session.
    if (!refreshSignalStatus())
    {
        emit errorOccurred(QStringLiteral("GVFG start blocked: cannot refresh the input signal."));
        return false;
    }
    if (!setPreview(previewHwnd))
        return false;

    if (!signalStatus().connected)
    {
        emit errorOccurred(QStringLiteral("GVFG start blocked: no locked input signal."));
        return false;
    }

    gvfg_status_t st = gvfg_set_channel_audio_enabled(
        handle_, GVFG_CHANNEL_0, audioEnabled ? 1 : 0);
    if (st != GVFG_OK)
    {
        emit errorOccurred(gvfgErrorMessage(
            "gvfg_set_channel_audio_enabled", st, handle_));
        setPreview(nullptr);
        return false;
    }

    audioFormat_ = {sizeof(gvfg_audio_format_t)};
    if (audioEnabled)
    {
        st = gvfg_get_channel_audio_format(handle_, GVFG_CHANNEL_0, &audioFormat_);
        if (st != GVFG_OK)
        {
            emit errorOccurred(gvfgErrorMessage(
                "gvfg_get_channel_audio_format", st, handle_));
            setPreview(nullptr);
            return false;
        }
        if (audioFormat_.sample_rate == 0 || audioFormat_.channels == 0 ||
            audioFormat_.bits_per_sample != 16)
        {
            emit errorOccurred(QStringLiteral("GVFG audio format is not supported by the WASAPI playback helper: %1 Hz, %2 ch, %3-bit")
                                   .arg(audioFormat_.sample_rate)
                                   .arg(audioFormat_.channels)
                                   .arg(audioFormat_.bits_per_sample));
            setPreview(nullptr);
            return false;
        }
    }

    for (uint32_t index = 0; index < osdSettings_.size(); ++index)
    {
        if (!osdSettings_[index])
            continue;
        OsdSettings settings = *osdSettings_[index];
        OsdPlacement placement;
        QString error;
        if (!normalizeOsdSettings(settings, &placement, &error))
        {
            emit errorOccurred(error);
            setPreview(nullptr);
            return false;
        }
        // A setting saved without a known frame size may turn out not to fit.
        // Keep it pending; the SDK skips OSD, not video capture, in that case.
        reportOsdSizeWarning(placement);
        st = applyOsdSettings(index, settings);
        if (st != GVFG_OK)
        {
            emit errorOccurred(gvfgErrorMessage("gvfg_set_channel_osd", st, handle_));
            setPreview(nullptr);
            return false;
        }
        osdSettings_[index] = std::move(settings);
    }
    updateOsdDiagnostics();

    st = gvfg_start_channel(handle_, GVFG_CHANNEL_0);
    if (st != GVFG_OK)
    {
        emit errorOccurred(gvfgErrorMessage("gvfg_start_channel", st, handle_));
        setPreview(nullptr);
        return false;
    }

    gvfg_playback_config_t playbackConfig{};
    gvfg_playback_default_config(&playbackConfig);
    playbackConfig.mode = audioEnabled ? GVFG_PLAYBACK_AUDIO_VIDEO : GVFG_PLAYBACK_VIDEO_ONLY;
    playbackConfig.audio_format = {audioFormat_.sample_rate, static_cast<uint16_t>(audioFormat_.channels),
                                  static_cast<uint16_t>(audioFormat_.bits_per_sample)};
    auto playbackStatus = gvfg_playback_set_sync_enabled(playback_, syncEnabled ? 1 : 0);
    if (playbackStatus == GVFG_PLAYBACK_OK && audioEnabled)
        playbackStatus = gvfg_playback_enable_audio_reconnect(playback_);
    if (playbackStatus == GVFG_PLAYBACK_OK)
        playbackStatus = gvfg_playback_start(playback_, &playbackConfig);
    if (playbackStatus != GVFG_PLAYBACK_OK)
    {
        emit errorOccurred(QStringLiteral("GVFG playback start failed: %1").arg(QString::fromUtf8(gvfg_playback_strerror(playbackStatus))));
        gvfg_stop_channel(handle_, GVFG_CHANNEL_0);
        return false;
    }
    gvfg_playback_set_volume(playback_, audioVolume_.load());
    running_ = true;
    audioEnabled_ = audioEnabled;
    latestVideoTimestampNs_.store(0, std::memory_order_release);
    signalConnected_.store(true, std::memory_order_release);
    stopRequested_.store(false, std::memory_order_release);
    readThread_ = std::thread([this]() { readLoop(); });
    if (audioEnabled_)
    {
        audioThread_ = std::thread([this]() { audioReadLoop(); });
    }
    return true;
}

bool GvfgSource::setPreview(void *previewHwnd)
{
    if (!handle_) return false;
    // Control calls run on the HWND thread; submissions use the same mutex.
    std::lock_guard<std::mutex> lock(playbackMutex_);
    if (!playback_ && gvfg_playback_create(&playback_) != GVFG_PLAYBACK_OK) return false;
    const auto status = gvfg_playback_attach_window(playback_, previewHwnd);
    if (status != GVFG_PLAYBACK_OK)
        emit errorOccurred(QString::fromUtf8(gvfg_playback_strerror(status)));
    return status == GVFG_PLAYBACK_OK;
}

void GvfgSource::setAudioVolume(float volume)
{
    audioVolume_.store(std::clamp(volume, 0.0f, 2.0f), std::memory_order_release);
    std::lock_guard<std::mutex> lock(playbackMutex_);
    if (playback_) gvfg_playback_set_volume(playback_, audioVolume_.load());
}

void GvfgSource::setAudioChannelGains(float left, float right)
{
    audioLeftGain_.store(std::clamp(left, 0.0f, 1.0f), std::memory_order_release);
    audioRightGain_.store(std::clamp(right, 0.0f, 1.0f), std::memory_order_release);
}

void GvfgSource::takeAudioPeaks(float *left, float *right)
{
    *left = audioPeakLeft_.exchange(0.0f, std::memory_order_acq_rel);
    *right = audioPeakRight_.exchange(0.0f, std::memory_order_acq_rel);
}

namespace
{
void storeMaxPeak(std::atomic<float> &peak, float value)
{
    float current = peak.load(std::memory_order_relaxed);
    while (value > current &&
           !peak.compare_exchange_weak(current, value, std::memory_order_acq_rel))
    {
    }
}

struct ChannelPeaks
{
    int left = 0;
    int right = 0;
};

// PCM is 16-bit interleaved (enforced in start()). Gains are <= 1, so no clipping.
// Returns the per-channel peak after the gains, as raw sample magnitudes.
ChannelPeaks applyChannelGains(std::vector<uint8_t> &pcm, uint32_t channels, float left, float right)
{
    ChannelPeaks peaks;
    if (channels == 0)
        return peaks;
    auto *samples = reinterpret_cast<int16_t *>(pcm.data());
    const size_t frameCount = pcm.size() / (sizeof(int16_t) * channels);
    const bool scale = channels >= 2 && (left != 1.0f || right != 1.0f);
    for (size_t i = 0; i < frameCount; ++i)
    {
        int16_t *frame = samples + i * channels;
        if (scale)
        {
            frame[0] = static_cast<int16_t>(std::lround(frame[0] * left));
            frame[1] = static_cast<int16_t>(std::lround(frame[1] * right));
        }
        peaks.left = std::max(peaks.left, std::abs(static_cast<int>(frame[0])));
        peaks.right = std::max(peaks.right, std::abs(static_cast<int>(frame[channels >= 2 ? 1 : 0])));
    }
    return peaks;
}
} // namespace

void GvfgSource::requestStop()
{
    {
        std::lock_guard<std::mutex> lock(signalMutex_);
        stopRequested_.store(true, std::memory_order_release);
    }
    signalCv_.notify_all();
}

void GvfgSource::stop()
{
    running_ = false;
    requestStop();
    snapshotCv_.notify_all();
    if (readThread_.joinable())
        readThread_.join();
    if (audioThread_.joinable())
        audioThread_.join();
    {
        std::lock_guard<std::mutex> lock(playbackMutex_);
        gvfg_playback_destroy(playback_);
        playback_ = nullptr;
    }
    stopRecording();
    if (handle_)
        gvfg_stop_channel(handle_, GVFG_CHANNEL_0);
    audioEnabled_ = false;
    audioFormat_ = {sizeof(gvfg_audio_format_t)};
    {
        std::lock_guard<std::mutex> lock(recordingMutex_);
        recordingWidth_ = 0;
        recordingHeight_ = 0;
        recordingPixelFormat_ = GVFG_PIXFMT_UNKNOWN;
    }
}

void GvfgSource::audioReadLoop()
{
    bool monitoringFailed = false;
    while (!stopRequested_.load(std::memory_order_acquire))
    {
        {
            std::unique_lock<std::mutex> lock(signalMutex_);
            signalCv_.wait(lock, [this]() {
                return stopRequested_.load(std::memory_order_acquire) ||
                       signalConnected_.load(std::memory_order_acquire);
            });
        }
        if (stopRequested_.load(std::memory_order_acquire))
            break;

        gvfg_audio_frame_t frame{sizeof(gvfg_audio_frame_t)};
        const gvfg_status_t st = gvfg_read_channel_audio_frame(
            handle_, GVFG_CHANNEL_0, &frame, 200);
        if (st == GVFG_ETIMEOUT)
            continue;
        if (st != GVFG_OK)
        {
            if (!stopRequested_.load(std::memory_order_acquire))
                emit errorOccurred(gvfgErrorMessage(
                    "gvfg_read_channel_audio_frame", st, handle_));
            break;
        }

        const auto *begin = static_cast<const uint8_t *>(frame.data);
        std::vector<uint8_t> pcm(begin, begin + frame.data_size);

        const gvfg_status_t releaseStatus =
            gvfg_release_channel_audio_frame(handle_, GVFG_CHANNEL_0, &frame);
        if (releaseStatus != GVFG_OK)
        {
            if (!stopRequested_.load(std::memory_order_acquire))
                emit errorOccurred(gvfgErrorMessage(
                    "gvfg_release_channel_audio_frame", releaseStatus, handle_));
            break;
        }

#ifdef QT6_VIEWER_ENABLE_GVFG_RECORDING
        {
            std::lock_guard<std::mutex> lock(recordingMutex_);
            if (recording_ && !recordingStopRequested_)
            {
                QueuedRecordingAudio queued;
                queued.data = pcm;
                queued.timestampNs = frame.timestamp_ns;
                constexpr size_t kMaxQueuedAudioPackets = 64;
                if (recordingAudioQueue_.size() >= kMaxQueuedAudioPackets)
                    recordingAudioQueue_.pop_front();
                recordingAudioQueue_.push_back(std::move(queued));
                recordingCv_.notify_one();
            }
        }
#endif

        // Recording already took its copy above; the gains affect monitoring only.
        const ChannelPeaks peaks = applyChannelGains(pcm, audioFormat_.channels,
                                                     audioLeftGain_.load(std::memory_order_acquire),
                                                     audioRightGain_.load(std::memory_order_acquire));
        // The playback helper applies Volume itself; fold it in so the meter is post-fader.
        const float volume = audioVolume_.load(std::memory_order_acquire) / 32768.0f;
        storeMaxPeak(audioPeakLeft_, peaks.left * volume);
        storeMaxPeak(audioPeakRight_, peaks.right * volume);

        // Keep sending fresh PCM while the helper retries the monitor output.
        gvfg_playback_status_t playbackStatus;
        {
            std::lock_guard<std::mutex> lock(playbackMutex_);
            playbackStatus = gvfg_playback_submit_audio(playback_, pcm.data(),
                static_cast<uint32_t>(pcm.size()), frame.timestamp_ns);
        }
        if (playbackStatus == GVFG_PLAYBACK_EAUDIO)
        {
            if (!monitoringFailed)
            {
                monitoringFailed = true;
                emit audioMonitoringChanged(false, QStringLiteral(
                    "Audio output disconnected. Retrying the Windows default output."));
            }
            continue;
        }
        if (playbackStatus == GVFG_PLAYBACK_OK && monitoringFailed)
        {
            monitoringFailed = false;
            emit audioMonitoringChanged(true, QStringLiteral("Audio monitoring reconnected."));
        }
        if (playbackStatus != GVFG_PLAYBACK_OK)
        {
            emit errorOccurred(QStringLiteral("GVFG audio playback stopped: %1").arg(QString::fromUtf8(gvfg_playback_strerror(playbackStatus))));
            requestStop();
            QMetaObject::invokeMethod(this, [this] { stop(); }, Qt::QueuedConnection);
            break;
        }
    }
}

QImage GvfgSource::captureSnapshot(int timeoutMs, QString *error)
{
    return captureSnapshotData(timeoutMs, error).image;
}

GvfgSource::Snapshot GvfgSource::captureSnapshotData(int timeoutMs, QString *error)
{
    Snapshot result;
    if (!running_)
    {
        if (error)
            *error = QStringLiteral("GVFG capture is not running.");
        return result;
    }

    {
        std::lock_guard<std::mutex> lock(snapshotMutex_);
        snapshotPending_ = true;
        snapshotComplete_ = false;
        snapshotImage_ = QImage();
        snapshotRawData_.clear();
        snapshotWidth_ = snapshotHeight_ = snapshotStrideBytes_ = 0;
        snapshotPixelFormat_ = GVFG_PIXFMT_UNKNOWN;
        snapshotBitDepth_ = 0;
        snapshotFrameId_ = 0;
        snapshotError_.clear();
    }

    std::unique_lock<std::mutex> lock(snapshotMutex_);
    const bool done = snapshotCv_.wait_for(lock,
                                           std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 2000),
                                           [this]() { return snapshotComplete_ || !running_; });
    if (!done)
    {
        snapshotPending_ = false;
        if (error)
            *error = QStringLiteral("Timed out waiting for a GVFG frame to snapshot.");
        return result;
    }

    if ((snapshotImage_.isNull() || snapshotRawData_.isEmpty()) && error)
        *error = snapshotError_.isEmpty() ? QStringLiteral("GVFG snapshot conversion is not supported for the current frame format.") : snapshotError_;
    result.image = snapshotImage_;
    result.rawData = snapshotRawData_;
    result.width = snapshotWidth_;
    result.height = snapshotHeight_;
    result.pixelFormat = snapshotPixelFormat_;
    result.bitDepth = snapshotBitDepth_;
    result.strideBytes = snapshotStrideBytes_;
    result.frameId = snapshotFrameId_;
    return result;
}

gvfg_signal_status_t GvfgSource::signalStatus() const
{
    std::lock_guard<std::mutex> lock(signalMutex_);
    return cachedSignal_;
}

bool GvfgSource::setVideoFormat(gvfg_pixel_format_t format)
{
    if (!handle_ || running_)
        return false;
    const gvfg_status_t st = gvfg_set_channel_video_format(handle_, GVFG_CHANNEL_0, format);
    if (st != GVFG_OK)
    {
        emit errorOccurred(gvfgErrorMessage(
            "gvfg_set_channel_video_format", st, handle_));
        return false;
    }
    return true;
}

void GvfgSource::resetPlaybackTimeline()
{
    std::lock_guard<std::mutex> lock(playbackMutex_);
    if (playback_) {
        const auto status = gvfg_playback_reset_timeline(playback_);
        if (status != GVFG_PLAYBACK_OK)
            emit errorOccurred(QStringLiteral("GVFG playback reset failed: %1").arg(QString::fromUtf8(gvfg_playback_strerror(status))));
    }
}

void GvfgSource::cacheSignalStatus(const gvfg_signal_status_t &status)
{
    bool connectedChanged;
    bool geometryChanged;
    {
        std::lock_guard<std::mutex> lock(signalMutex_);
        connectedChanged = cachedSignal_.connected != status.connected;
        geometryChanged = connectedChanged || cachedSignal_.width != status.width ||
                          cachedSignal_.height != status.height;
        cachedSignal_ = status;
        if (geometryChanged)
            ++signalGeometryGeneration_;
    }
    if (connectedChanged)
        emit signalStatusChanged(status.connected != 0);
    if (geometryChanged)
        emit osdFrameSizeChanged();
}

void GvfgSource::pollEvents()
{
    if (!handle_)
        return;
    gvfg_event_t event{sizeof(gvfg_event_t)};
    while (gvfg_poll_channel_event(handle_, GVFG_CHANNEL_0, &event, 0) == GVFG_OK)
    {
        const int eventType = event.type;
        const gvfg_video_mode_t &mode = event.mode;
        const QString modeText = !mode.connected
            ? QStringLiteral("no signal")
            : QStringLiteral("%1x%2 @ %3/%4")
                  .arg(mode.width).arg(mode.height)
                  .arg(mode.frame_rate_num).arg(mode.frame_rate_den);
        emit eventOccurred(QStringLiteral("GVFG event %1 | %2 | after frame %3")
                               .arg(gvfgEventName(eventType), modeText)
                               .arg(event.last_frame_id));
        if (eventType == GVFG_EVENT_VIDEO_INPUT_UNPLUG)
        {
            gvfg_signal_status_t status{sizeof(gvfg_signal_status_t)};
            status.channel = GVFG_CHANNEL_0;
            cacheSignalStatus(status);
        }
        else if (eventType == GVFG_EVENT_VIDEO_FORMAT_CHANGED ||
                 eventType == GVFG_EVENT_VIDEO_INPUT_PLUGIN)
        {
            gvfg_signal_status_t status{sizeof(gvfg_signal_status_t)};
            if (gvfg_get_channel_signal_status(handle_, GVFG_CHANNEL_0, &status) == GVFG_OK)
                cacheSignalStatus(status);
        }
        if (eventType == GVFG_EVENT_VIDEO_INPUT_UNPLUG)
        {
            signalConnected_.store(false, std::memory_order_release);
            latestVideoTimestampNs_.store(0, std::memory_order_release);
            resetPlaybackTimeline();
        }
        else if (eventType == GVFG_EVENT_VIDEO_FORMAT_CHANGED)
        {
            latestVideoTimestampNs_.store(0, std::memory_order_release);
            resetPlaybackTimeline();
        }
        else if (eventType == GVFG_EVENT_VIDEO_INPUT_PLUGIN)
        {
            latestVideoTimestampNs_.store(0, std::memory_order_release);
            resetPlaybackTimeline();
            {
                std::lock_guard<std::mutex> lock(signalMutex_);
                signalConnected_.store(true, std::memory_order_release);
            }
            signalCv_.notify_all();
        }
        event = {sizeof(gvfg_event_t)};
    }
}

bool GvfgSource::refreshSignalStatus()
{
    if (!handle_)
        return false;

    gvfg_signal_status_t status{sizeof(gvfg_signal_status_t)};
    if (gvfg_get_channel_signal_status(handle_, GVFG_CHANNEL_0, &status) != GVFG_OK)
        return false;

    cacheSignalStatus(status);
    return true;
}

gvfg_runtime_info_t GvfgSource::runtimeInfo() const
{
    gvfg_runtime_info_t info{sizeof(gvfg_runtime_info_t)};
    if (handle_)
        gvfg_get_channel_runtime_info(handle_, GVFG_CHANNEL_0, &info);
    return info;
}

gvfg_status_t GvfgSource::readRegister(uint32_t offset, uint32_t *outValue) const
{
    if (!handle_)
        return GVFG_ESTATE;
    return gvfg_debug_read_register(handle_, offset, outValue);
}

gvfg_status_t GvfgSource::writeRegister(uint32_t offset, uint32_t value) const
{
    if (!handle_)
        return GVFG_ESTATE;
    return gvfg_debug_write_register(handle_, offset, value);
}

gvfg_preview_info_t GvfgSource::previewInfo() const
{
    gvfg_preview_info_t info{};
    std::lock_guard<std::mutex> lock(playbackMutex_);
    if (playback_) gvfg_playback_get_preview_info(playback_, &info);
    return info;
}

gvfg_preview_stats_t GvfgSource::previewStats() const
{
    gvfg_preview_stats_t stats{};
    std::lock_guard<std::mutex> lock(playbackMutex_);
    if (playback_) gvfg_playback_get_preview_stats(playback_, &stats);
    return stats;
}

void GvfgSource::readLoop()
{
#ifdef QT6_VIEWER_ENABLE_DELIVERY_DIAGNOSTICS
    constexpr unsigned int deliveryWarmupFrames = 300;
    constexpr unsigned int deliveryReportFrames = 10000;
    struct DeliveryConditions
    {
        uint64_t epoch = (std::numeric_limits<uint64_t>::max)();
        uint64_t signalGeneration = 0;
        int width = 0;
        int height = 0;
        int format = 0;
        int stride = 0;
        int mode = 0; // 0=OFF, 1=applied, 2/3/4=requested but bypassed.
        uint32_t roiWidth = 0;
        uint32_t roiHeight = 0;
        unsigned int warmupRemaining = deliveryWarmupFrames;
    };
    struct DeliveryBatch
    {
        unsigned int count = 0;
        unsigned int rebuilt = 0;
        double totalMs = 0;
        double maximumMs = 0;
        double acquisitionTotalMs = 0;
        double acquisitionMaximumMs = 0;
        double preparationMaximumMs = 0;
        double stageTotal[GVFG_DEBUG_OSD_STAGE_COUNT]{};
        double stageMaximum[GVFG_DEBUG_OSD_STAGE_COUNT]{};
    };
    DeliveryConditions deliveryConditions;
    DeliveryBatch deliveryBatch;
    static constexpr struct
    {
        gvfg_debug_osd_stage_t stage;
        const char *label;
    } displayedStages[] = {
        {GVFG_DEBUG_OSD_UPLOAD, "上傳原始畫面的疊字區域"},
        {GVFG_DEBUG_OSD_SUBMIT, "提交 GPU 疊字工作"},
        {GVFG_DEBUG_OSD_FRAME_COPY, "CPU 額外複製完整畫面"},
        {GVFG_DEBUG_OSD_READBACK_WAIT, "等待 GPU 完成並取得結果"},
        {GVFG_DEBUG_OSD_ROI_COPY, "CPU 將疊字結果貼回完整畫面"},
        {GVFG_DEBUG_OSD_BACKEND_RELEASE, "交付前釋放原始擷取畫面"}};
#endif
    while (!stopRequested_.load(std::memory_order_acquire))
    {
        uint64_t signalGeneration;
        {
            std::unique_lock<std::mutex> lock(signalMutex_);
            signalCv_.wait(lock, [this]() {
                return stopRequested_.load(std::memory_order_acquire) ||
                       signalConnected_.load(std::memory_order_acquire);
            });
            signalGeneration = signalGeometryGeneration_;
        }
        if (stopRequested_.load(std::memory_order_acquire))
            break;

        gvfg_frame_t frame{sizeof(gvfg_frame_t)};
#ifdef QT6_VIEWER_ENABLE_DELIVERY_DIAGNOSTICS
        const uint64_t osdEpochBefore = osdDiagnosticEpoch_.load(std::memory_order_acquire);
        bool osdRequested = false;
        bool osdVisible = false;
        std::array<uint32_t, GVFG_OSD_SLOT_COUNT> osdWidths{}, osdHeights{};
        std::array<bool, GVFG_OSD_SLOT_COUNT> osdInk{};
        for (uint32_t i = 0; i < osdDiagnostics_.size(); ++i)
        {
            const auto &d = osdDiagnostics_[i];
            osdRequested = osdRequested || d.configured.load(std::memory_order_relaxed);
            osdInk[i] = d.visible.load(std::memory_order_relaxed) && d.ink.load(std::memory_order_relaxed);
            osdVisible = osdVisible || osdInk[i];
            osdWidths[i] = d.width.load(std::memory_order_relaxed);
            osdHeights[i] = d.height.load(std::memory_order_relaxed);
        }
        gvfg_debug_frame_read_timing_t readTiming{};
        const auto &osdTiming = readTiming.osd;
        const gvfg_status_t st = handle_ ? gvfg_debug_read_channel_frame_profiled(
            handle_, GVFG_CHANNEL_0, &frame, &readTiming, 200) : GVFG_ESTATE;
#else
        const gvfg_status_t st = handle_ ? gvfg_read_channel_frame(handle_, GVFG_CHANNEL_0, &frame, 200) : GVFG_ESTATE;
#endif
#ifdef QT6_VIEWER_ENABLE_DELIVERY_DIAGNOSTICS
        // Take this timestamp before any preview, recording, mutex, or UI work.
        const uint64_t receivedNs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
        const uint64_t osdEpochAfter = osdDiagnosticEpoch_.load(std::memory_order_acquire);
#endif
        if (st == GVFG_OK)
        {
            bool connectedChanged = false;
            bool geometryChanged = false;
            {
                std::lock_guard<std::mutex> lock(signalMutex_);
                // A format/unplug event can overtake an in-flight read. Do
                // not restore old geometry (and re-clamp saved OSD) from it.
                if (signalGeneration == signalGeometryGeneration_)
                {
                    connectedChanged = cachedSignal_.connected == 0;
                    geometryChanged = connectedChanged || cachedSignal_.width != frame.width ||
                                      cachedSignal_.height != frame.height;
                    cachedSignal_.connected = 1;
                    cachedSignal_.channel = GVFG_CHANNEL_0;
                    cachedSignal_.width = frame.width;
                    cachedSignal_.height = frame.height;
                    cachedSignal_.pixel_format = frame.pixel_format;
                    cachedSignal_.bit_depth = frame.bit_depth;
                    if (geometryChanged)
                        ++signalGeometryGeneration_;
                }
            }
            if (connectedChanged)
                emit signalStatusChanged(true);
            if (geometryChanged)
                emit osdFrameSizeChanged();
            latestVideoTimestampNs_.store(frame.timestamp_ns, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lock(recordingMutex_);
                if (!recording_)
                {
                    recordingWidth_ = frame.width;
                    recordingHeight_ = frame.height;
                    recordingPixelFormat_ = frame.pixel_format;
                }
            }

            {
                gvfg_playback_video_frame_t playbackFrame{};
                auto &previewFrame = playbackFrame.image;
                previewFrame.data = frame.data;
                previewFrame.data_size = frame.data_size;
                previewFrame.width = frame.width;
                previewFrame.height = frame.height;
                previewFrame.pixel_format = frame.pixel_format;
                previewFrame.bit_depth = frame.bit_depth;
                previewFrame.row_bytes = frame.row_stride_bytes;
                previewFrame.frame_id = frame.frame_id;
                playbackFrame.timestamp_ns = frame.timestamp_ns;
                gvfg_playback_status_t playbackStatus;
                {
                    std::lock_guard<std::mutex> lock(playbackMutex_);
                    playbackStatus = gvfg_playback_submit_video(playback_, &playbackFrame);
                }
                if (playbackStatus != GVFG_PLAYBACK_OK)
                {
                    // Release below before queued GUI teardown joins the readers.
                    emit errorOccurred(QStringLiteral("GVFG video playback stopped: %1").arg(QString::fromUtf8(gvfg_playback_strerror(playbackStatus))));
                    requestStop();
                    QMetaObject::invokeMethod(this, [this] { stop(); }, Qt::QueuedConnection);
                }
            }

            bool snapshotRequested = false;
            {
                std::lock_guard<std::mutex> lock(snapshotMutex_);
                if (snapshotPending_)
                {
                    snapshotPending_ = false;
                    snapshotRequested = true;
                }
            }
            if (snapshotRequested)
            {
                const QImage image = frameToImage(frame);
                QByteArray rawData;
                const int minRowBytes = frame.width *
                    (frame.pixel_format == GVFG_PIXFMT_Y210 ? 4 : 2);
                if (frameHasRows(frame, minRowBytes))
                {
                    rawData.resize(frame.row_stride_bytes * frame.height);
                    rawData.fill('\0');
                    const char *source = static_cast<const char *>(frame.data);
                    for (int y = 0; y < frame.height; ++y)
                    {
                        const size_t sourceOffset =
                            static_cast<size_t>(y) * static_cast<size_t>(frame.row_stride_bytes);
                        const size_t available = frame.data_size > sourceOffset
                            ? static_cast<size_t>(frame.data_size) - sourceOffset
                            : 0;
                        const size_t copyBytes =
                            std::min(static_cast<size_t>(frame.row_stride_bytes), available);
                        std::memcpy(rawData.data() + qsizetype(y) * frame.row_stride_bytes,
                                    source + sourceOffset, copyBytes);
                    }
                }
                {
                    std::lock_guard<std::mutex> lock(snapshotMutex_);
                    snapshotImage_ = image;
                    snapshotRawData_ = rawData;
                    snapshotWidth_ = frame.width;
                    snapshotHeight_ = frame.height;
                    snapshotPixelFormat_ = frame.pixel_format;
                    snapshotBitDepth_ = frame.bit_depth;
                    snapshotStrideBytes_ = frame.row_stride_bytes;
                    snapshotFrameId_ = frame.frame_id;
                    snapshotError_ = rawData.isEmpty()
                                         ? QStringLiteral("GVFG snapshot frame has an invalid RAW layout.")
                                         : (image.isNull()
                                                ? QStringLiteral("GVFG snapshot preview conversion is not supported for the current frame format.")
                                                : QString());
                    snapshotComplete_ = true;
                }
                snapshotCv_.notify_all();
            }

            if (analysisFrameRequested_.exchange(false, std::memory_order_acq_rel))
                emit analysisFrameReady(frameToImage(frame));

            writeRecordingFrame(frame);
            const gvfg_status_t releaseStatus = gvfg_release_channel_frame(handle_, GVFG_CHANNEL_0, &frame);
            if (releaseStatus != GVFG_OK)
            {
                emit errorOccurred(gvfgErrorMessage(
                    "gvfg_release_channel_frame", releaseStatus, handle_));
                break;
            }
#ifdef QT6_VIEWER_ENABLE_DELIVERY_DIAGNOSTICS
            // Skip warmup frames, then report non-overlapping batches of valid frames.
            // Never mix settings, formats, or reads overlapping Apply/Clear.
            // Log after release via the existing queued signal, not disk I/O.
            if ((osdEpochBefore & 1u) != 0 || osdEpochBefore != osdEpochAfter ||
                frame.timestamp_ns == 0 || receivedNs < frame.timestamp_ns ||
                readTiming.acquisition_begin_ns == 0 || frame.timestamp_ns < readTiming.acquisition_begin_ns ||
                osdTiming.frame_id != frame.frame_id)
                deliveryConditions = {};
            else
            {
                int mode = osdTiming.osd_applied ? 1 : 0;
                if (osdRequested && !osdTiming.osd_applied)
                {
                    bool anyFits = false;
                    for (uint32_t i = 0; i < osdInk.size(); ++i)
                        anyFits = anyFits || (osdInk[i] && osdWidths[i] <= static_cast<uint32_t>(frame.width) &&
                                              osdHeights[i] <= static_cast<uint32_t>(frame.height));
                    mode = !osdVisible ? 3 : !anyFits ? 2 : 4;
                }
                if (deliveryConditions.epoch != osdEpochAfter ||
                    deliveryConditions.signalGeneration != signalGeneration || deliveryConditions.mode != mode ||
                    deliveryConditions.width != frame.width || deliveryConditions.height != frame.height ||
                    deliveryConditions.format != frame.pixel_format || deliveryConditions.stride != frame.row_stride_bytes ||
                    deliveryConditions.roiWidth != osdTiming.roi_width || deliveryConditions.roiHeight != osdTiming.roi_height)
                {
                    deliveryConditions = {};
                    deliveryBatch = {};
                    deliveryConditions.epoch = osdEpochAfter;
                    deliveryConditions.signalGeneration = signalGeneration;
                    deliveryConditions.mode = mode;
                    deliveryConditions.width = frame.width;
                    deliveryConditions.height = frame.height;
                    deliveryConditions.format = frame.pixel_format;
                    deliveryConditions.stride = frame.row_stride_bytes;
                    deliveryConditions.roiWidth = osdTiming.roi_width;
                    deliveryConditions.roiHeight = osdTiming.roi_height;
                }
                if (deliveryConditions.warmupRemaining > 0)
                {
                    --deliveryConditions.warmupRemaining;
                    continue;
                }
                const double acquisitionMs = static_cast<double>(frame.timestamp_ns - readTiming.acquisition_begin_ns) / 1e6;
                const double deliveryMs = static_cast<double>(receivedNs - readTiming.acquisition_begin_ns) / 1e6;
                deliveryBatch.totalMs += deliveryMs;
                deliveryBatch.maximumMs = (std::max)(deliveryBatch.maximumMs, deliveryMs);
                deliveryBatch.acquisitionTotalMs += acquisitionMs;
                deliveryBatch.acquisitionMaximumMs = (std::max)(deliveryBatch.acquisitionMaximumMs, acquisitionMs);
                deliveryBatch.rebuilt += osdTiming.surface_rebuilt ? 1u : 0u;
                // Compute the grouped maximum per frame, not by adding maxima
                // that may have occurred on different frames.
                const double preparationMs = osdTiming.stage_ms[GVFG_DEBUG_OSD_LOCK_WAIT] +
                    osdTiming.stage_ms[GVFG_DEBUG_OSD_SURFACE] + osdTiming.stage_ms[GVFG_DEBUG_OSD_PREPARE];
                deliveryBatch.preparationMaximumMs = (std::max)(deliveryBatch.preparationMaximumMs, preparationMs);
                for (int stage = 0; stage < GVFG_DEBUG_OSD_STAGE_COUNT; ++stage)
                {
                    deliveryBatch.stageTotal[stage] += osdTiming.stage_ms[stage];
                    deliveryBatch.stageMaximum[stage] = (std::max)(deliveryBatch.stageMaximum[stage], osdTiming.stage_ms[stage]);
                }
                if (++deliveryBatch.count == deliveryReportFrames)
                {
                    const char *modeName = mode == 0 ? "OFF" : mode == 1 ? "ON"
                        : mode == 2 ? "ON，但文字太大，未疊字"
                        : mode == 3 ? "ON，但文字全為空白，未疊字" : "ON，但未疊字";
                    QString report = QStringLiteral("[OSD %1] %2 張耗時，單位 ms（平均 / 最大，已排除前 %3 張暖機畫面）")
                        .arg(QString::fromUtf8(modeName)).arg(deliveryReportFrames).arg(deliveryWarmupFrames);
                    const double preparationTotal = deliveryBatch.stageTotal[GVFG_DEBUG_OSD_LOCK_WAIT] +
                        deliveryBatch.stageTotal[GVFG_DEBUG_OSD_SURFACE] + deliveryBatch.stageTotal[GVFG_DEBUG_OSD_PREPARE];
                    report += QStringLiteral("\n  1. 取得原始畫面（含必要的複製）：%1 / %2")
                        .arg(deliveryBatch.acquisitionTotalMs / deliveryBatch.count, 0, 'f', 3)
                        .arg(deliveryBatch.acquisitionMaximumMs, 0, 'f', 3);
                    report += QStringLiteral("\n  2. 準備文字與輸出空間：%1 / %2")
                        .arg(preparationTotal / deliveryBatch.count, 0, 'f', 3)
                        .arg(deliveryBatch.preparationMaximumMs, 0, 'f', 3);
                    int step = 3;
                    for (const auto &item : displayedStages)
                    {
                        report += QStringLiteral("\n  %1. %2：%3 / %4").arg(step++)
                            .arg(QString::fromUtf8(item.label))
                            .arg(deliveryBatch.stageTotal[item.stage] / deliveryBatch.count, 0, 'f', 3)
                            .arg(deliveryBatch.stageMaximum[item.stage], 0, 'f', 3);
                    }
                    report += QStringLiteral("\n  取資料到交付上層總耗時（不含等下一張）：%1 / %2")
                        .arg(deliveryBatch.totalMs / deliveryBatch.count, 0, 'f', 3)
                        .arg(deliveryBatch.maximumMs, 0, 'f', 3);
                    if (deliveryBatch.rebuilt != 0)
                        report += QStringLiteral("\n  備註：這組包含 %1 次文字或 GPU 資源初始化。")
                            .arg(deliveryBatch.rebuilt);
                    emit eventOccurred(report);
                    deliveryBatch = {};
                }
            }
#endif
            continue;
        }

        if (st == GVFG_ETIMEOUT)
        {
#ifdef QT6_VIEWER_ENABLE_DELIVERY_DIAGNOSTICS
            deliveryConditions = {};
#endif
            continue;
        }
        if (stopRequested_.load(std::memory_order_acquire) || st == GVFG_ESTATE)
            break;

        emit errorOccurred(gvfgErrorMessage(
            "gvfg_read_channel_frame", st, handle_));
        break;
    }
}
