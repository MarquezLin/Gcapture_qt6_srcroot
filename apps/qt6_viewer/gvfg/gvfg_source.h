#pragma once

#include <QObject>
#include <QByteArray>
#include <QImage>
#include <QSize>
#include <QString>
#include <QStringList>

#include <gvfg_osd.h>
#include <gvfg_playback.h>
#include "backend/capture_source.h"

#include <atomic>
#include <array>
#include <condition_variable>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef QT6_VIEWER_ENABLE_GVFG_RECORDING
class FfmpegVideoRecorder;
#endif

class GvfgSource final : public QObject, public CaptureSource
{
    Q_OBJECT

public:
    struct Snapshot
    {
        QImage image;
        QByteArray rawData;
        int width = 0;
        int height = 0;
        int pixelFormat = GVFG_PIXFMT_UNKNOWN;
        int bitDepth = 0;
        int strideBytes = 0;
        uint64_t frameId = 0;
    };

    struct OsdPlacement
    {
        QSize textSize;
        QSize frameSize;
        bool frameKnown() const { return frameSize.width() > 0 && frameSize.height() > 0; }
        bool fits() const
        {
            return !frameKnown() || (textSize.width() <= frameSize.width() &&
                                     textSize.height() <= frameSize.height());
        }
    };

    explicit GvfgSource(QObject *parent = nullptr);
    ~GvfgSource() override;

    static QStringList enumerateDevices();

    bool open(int deviceIndex, bool zeroCopyEnabled);
    CaptureBackend backend() const override { return CaptureBackend::Gvfg; }
    void close() override;
    bool start(void *previewHwnd, int deviceIndex,
               bool zeroCopyEnabled, bool audioEnabled, bool syncEnabled);
    bool setPreview(void *previewHwnd);
    void stop() override;
    bool isOpen() const override { return handle_ != nullptr; }
    int openedDeviceIndex() const { return openedDeviceIndex_; }
    bool zeroCopyEnabled() const { return zeroCopyEnabled_; }
    bool setVideoFormat(gvfg_pixel_format_t format);
    bool osdPlacement(const QString &text, const QString &fontFamily, uint32_t fontSizePx,
                      OsdPlacement *placement, QString *error) const;
    bool setOsd(uint32_t index, const QString &text, const QString &fontFamily, int x, int y, uint32_t fontSizePx,
                uint32_t colorRgb, QString *error);
    bool clearOsd(uint32_t index, QString *error);
    bool setOsdVisible(uint32_t index, bool visible, QString *error);
    void pollEvents();
    bool refreshSignalStatus();
    bool isRunning() const override { return running_; }
    bool audioEnabled() const { return audioEnabled_; }
    gvfg_audio_format_t audioFormat() const { return audioFormat_; }
    void setAudioVolume(float volume);
    // Monitoring only: scales the first two PCM channels before playback.
    void setAudioChannelGains(float left, float right);
    // Post-fader peak amplitude (0..1, above 1 clips) per channel since the last call.
    // Mono input reports the same value for both channels.
    void takeAudioPeaks(float *left, float *right);
    bool startRecording(const QString &path, int fpsNum, int fpsDen, int bitrateKbps,
                        uint32_t segmentDurationSeconds, int audioOffsetMs, QString *error);
    void stopRecording();
    bool isRecording() const;
    uint64_t recordingFrames() const;
    uint64_t recordingDroppedFrames() const;
    struct RecordingSummary
    {
        QStringList files;
        uint64_t durationNs = 0;
        bool finalized = false;
    };
    RecordingSummary recordingSummary() const;
    QImage captureSnapshot(int timeoutMs, QString *error);
    // Asks the read thread to convert the next video frame to BGRA and emit
    // analysisFrameReady() once. Frames are converted only when requested.
    void requestAnalysisFrame() { analysisFrameRequested_.store(true, std::memory_order_release); }
    Snapshot captureSnapshotData(int timeoutMs, QString *error);

    gvfg_signal_status_t signalStatus() const;
    gvfg_runtime_info_t runtimeInfo() const;
    gvfg_preview_info_t previewInfo() const;
    gvfg_preview_stats_t previewStats() const;
    gvfg_status_t readRegister(uint32_t offset, uint32_t *outValue) const;
    gvfg_status_t writeRegister(uint32_t offset, uint32_t value) const;

signals:
    void frameReady(const QImage &image);
    // Emitted from the read thread; the image is null if the frame format
    // cannot be converted to BGRA.
    void analysisFrameReady(const QImage &image);
    void eventOccurred(const QString &message);
    void errorOccurred(const QString &message);
    void audioMonitoringChanged(bool connected, const QString &message);
    void signalStatusChanged(bool connected);
    void osdFrameSizeChanged();

private:
    struct OsdSettings
    {
        QByteArray text;
        QByteArray fontFamily;
        bool visible = true;
        int x = 0;
        int y = 0;
        uint32_t fontSizePx = 0;
        uint32_t colorRgb = 0x00ffffffu;
        uint32_t textWidth = 0;
        uint32_t textHeight = 0;
    };

    gvfg_status_t applyOsdSettings(uint32_t index, const OsdSettings &settings);
    void updateOsdDiagnostics();
    void storeOsdDiagnostic(uint32_t index, const OsdSettings *settings);
    bool normalizeOsdSettings(OsdSettings &settings, OsdPlacement *placement,
                              QString *error) const;
    void adjustOsdForFrameSize();
    void reportOsdSizeWarning(const OsdPlacement &placement);
    void cacheSignalStatus(const gvfg_signal_status_t &status);
    void readLoop();
    void audioReadLoop();
    void resetPlaybackTimeline();
    void requestStop();
    void writeRecordingFrame(const gvfg_frame_t &frame);
#ifdef QT6_VIEWER_ENABLE_GVFG_RECORDING
    void recordingLoop();
#endif

    gvfg_handle handle_ = nullptr;
    int openedDeviceIndex_ = -1;
    bool zeroCopyEnabled_ = false;
    // Applied UI settings outlive SDK sessions, including Stop and failed Start.
    std::array<std::optional<OsdSettings>, GVFG_OSD_SLOT_COUNT> osdSettings_;
    QString osdSizeWarning_;
    // Even epoch = stable; odd = a GUI-thread OSD API call is in progress.
    // readLoop never reads GUI-owned osdSettings_ directly.
    std::atomic<uint64_t> osdDiagnosticEpoch_{0};
    struct OsdDiagnostic
    {
        std::atomic_bool configured{false}, visible{false}, ink{false};
        std::atomic<uint32_t> width{0}, height{0};
    };
    std::array<OsdDiagnostic, GVFG_OSD_SLOT_COUNT> osdDiagnostics_;
    mutable std::mutex signalMutex_;
    std::condition_variable signalCv_;
    std::atomic_bool signalConnected_{false};
    gvfg_signal_status_t cachedSignal_{};
    uint64_t signalGeometryGeneration_ = 0; // Protected by signalMutex_.
    gvfg_playback playback_ = nullptr;
    std::thread readThread_;
    std::thread audioThread_;
    mutable std::mutex playbackMutex_;
    std::atomic<uint64_t> latestVideoTimestampNs_{0};
    std::atomic_bool stopRequested_{false};
    std::atomic_bool analysisFrameRequested_{false};
    std::atomic<float> audioVolume_{1.0f};
    std::atomic<float> audioLeftGain_{1.0f};
    std::atomic<float> audioRightGain_{1.0f};
    std::atomic<float> audioPeakLeft_{0.0f};
    std::atomic<float> audioPeakRight_{0.0f};
    bool audioEnabled_ = false;
    gvfg_audio_format_t audioFormat_{sizeof(gvfg_audio_format_t)};
    mutable std::mutex recordingMutex_;
    std::mutex snapshotMutex_;
    std::condition_variable snapshotCv_;
    bool snapshotPending_ = false;
    bool snapshotComplete_ = false;
    QImage snapshotImage_;
    QByteArray snapshotRawData_;
    int snapshotWidth_ = 0;
    int snapshotHeight_ = 0;
    int snapshotPixelFormat_ = GVFG_PIXFMT_UNKNOWN;
    int snapshotBitDepth_ = 0;
    int snapshotStrideBytes_ = 0;
    uint64_t snapshotFrameId_ = 0;
    QString snapshotError_;
    bool recording_ = false;
    uint64_t recordingFrames_ = 0;
    uint64_t recordingDroppedFrames_ = 0;
    RecordingSummary recordingSummary_;
    int recordingWidth_ = 0;
    int recordingHeight_ = 0;
    int recordingPixelFormat_ = GVFG_PIXFMT_UNKNOWN;
#ifdef QT6_VIEWER_ENABLE_GVFG_RECORDING
    struct RecordingConfig
    {
        std::string path;
        int fpsNum = 30;
        int fpsDen = 1;
        int bitrateKbps = 8000;
        uint32_t segmentDurationSeconds = 600;
        int audioOffsetMs = 0;
    };

    bool recordingOpenPending_ = false;
    bool recordingStopRequested_ = false;
    bool recordingCopyInProgress_ = false;
    QString recordingStartError_;
    uint64_t recordingTimelineOriginNs_ = 0;
    RecordingConfig recordingConfig_;
    static constexpr size_t kRecordingSlotCount = 4;
    struct RecordingSlot
    {
        std::vector<uint8_t> rawData;
        int width = 0;
        int height = 0;
        int rowStrideBytes = 0;
        int pixelFormat = GVFG_PIXFMT_UNKNOWN;
        int bitDepth = 0;
        uint64_t frameId = 0;
        int64_t pts = 0;
    };
    struct QueuedRecordingAudio
    {
        std::vector<uint8_t> data;
        uint64_t timestampNs = 0;
    };
    std::condition_variable recordingCv_;
    std::vector<RecordingSlot> recordingSlots_;
    std::vector<size_t> freeRecordingSlots_;
    std::vector<size_t> pendingRecordingSlots_;
    std::vector<uint8_t> recordingNv12Buffer_;
    std::deque<QueuedRecordingAudio> recordingAudioQueue_;
    std::thread recordingThread_;
#endif
    bool running_ = false;
};
