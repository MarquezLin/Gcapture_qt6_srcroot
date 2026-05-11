#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QImage>
#include <QLabel>
#include <QDateTime>
#include <QString>
#include <QDockWidget>
#include <QTimer>
#include <QPlainTextEdit>
#include <QByteArray>
#include <memory>
#include <gcapture.h>
#include <cstdint>
#include "inputinfodialog.h"
#include "displayinfodialog.h"
#include "procamp.h"
#include "info/capture_device_info.h"
#include "info/display_output_info.h"
#include "previewwindow.h"
#include "tiff_analyzer.h"

#ifdef _WIN32
#include "capturesdk/capture_sdk_source.h"
#endif

QT_BEGIN_NAMESPACE
namespace Ui
{
    class MainWindow;
}
QT_END_NAMESPACE

class inputinfodialog;
class previewwindow;
class AiModuleLoader;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    void onStart();
    void onStop();
    void onRecord();
    void onShowEdid();
    void onFrameArrived(const QImage &);
    void onToggleDebugLog(bool checked);
    void appendDebugLog(const QString &line);
    void onOpenLogFolder();
    void onOpenRecordFolder();
    void onOpenSnapshot();
    void onOpenGigabyteRaw();
    void onShowInputInfo();
    void onShowDisplayInfo();
    void onSnapshot();
    void onOpenTiffAnalyze();

    void on_btnPreview_clicked();

private:
    Ui::MainWindow *ui;
    // QLabel *view_;
    gcap_handle h_{};
    int deviceIndex_ = 0;
    bool recording_ = false;

#ifdef _WIN32
    CaptureSdkSource *capSdk_ = nullptr;
    bool usingCaptureSdk_ = false;
#endif

    // ---- 實際輸入來源資訊（由每一幀 frame 更新）----
    uint64_t lastFramePtsNs_ = 0; // 最後一幀的 pts
    int lastFrameWidth_ = 0;      // 最後一幀寬
    int lastFrameHeight_ = 0;     // 最後一幀高
    double avgFps_ = 0.0;         // 平滑後的實際 FPS

    // ---- 錄影相關資訊（給 UI 顯示）----
    gcap_profile_t currentProfile_{}; // onStart 時記錄目前用的 profile
    QDateTime recordStartTime_;       // 開始錄影時間（用來估算 bitrate）
    QString recordPath_;              // 錄影檔完整路徑
    QString recordEncoderName_;       // encoder 名稱（H.264/HEVC …）
    QImage lastFrameImage_;
    QString recordAudioDeviceIdUtf8_;

    // ---- GPU / Adapter 選擇（給 NV12→RGBA 用）----
    int gpuIndex_ = -1; // 對應 DXGI EnumAdapters1 的 index，-1 = default
    QString gpuName_;   // UI 上顯示的 GPU 名稱（與 ComboBox 同步）

    // ---- Debug Log 視窗 ----
    QDockWidget *debugDock_ = nullptr;
    QPlainTextEdit *debugText_ = nullptr;

    static void s_vcb(const gcap_frame_t *f, void *u);
    static void s_pcb(const gcap_frame_packet_t *pkt, void *u);
    static void s_ecb(gcap_status_t c, const char *m, void *u);
    // === 全專案共用的集中 log 入口（UI + DLL callback 都用這個）===
    static void postLog(const QString &line, bool isError = false);

    inputinfodialog *infoDlg_ = nullptr;
    DisplayInfoDialog *DpinfoDlg_ = nullptr;
    ProcAmp *procampDlg_ = nullptr;
    gcap_procamp_t m_currentProcAmp{};
    QString lastInfoText_;
    QString lastCapturePropsText_;
    CaptureDeviceInfo captureInfo_;
    DisplayOutputInfo displayInfo_;
    previewwindow *previewWindow_ = nullptr;
    std::unique_ptr<AiModuleLoader> aiModule_;
    previewwindow *rawPreviewWindow_ = nullptr;
    class TiffAnalysisDialog *tiffAnalysisDlg_ = nullptr;
    TiffBitDepthReport lastTiffReport_{};

    qint64 lastPropsQueryMs_ = 0;
    int cachedDeviceCapsBackend_ = -1;
    int cachedDeviceCapsIndex_ = -1;
    QStringList cachedSupportedFormats_;
    QStringList cachedPropertyPages_;
    bool usePacketCallback_ = false;
    bool packetLogOnly_ = false;
    uint64_t lastVideoCallbackPtsNs_ = 0;
    uint64_t lastPacketCallbackPtsNs_ = 0;
    uint64_t framePacketLogCount_ = 0;
    uint64_t framePacketSessionId_ = 0;
    QTimer *runtimeStatusTimer_ = nullptr;
    QString lastRuntimeStatusText_;
    bool suppressAuxDialogRefresh_ = false;
    bool openingTiffDialog_ = false;
    QString lastPixelFormatWarningKey_;
    bool initialPreviewSizeApplied_ = false;
    void updateRuntimeStatusUi();
    void applyInitialPreviewSizeFromSource(int width, int height);
    int currentDeviceIndex() const;
    QString currentDeviceText() const;
    QString currentAudioInfoText() const;
    void ensureSignalInfoDialog();
    void ensureDisplayInfoDialog();
    void showAndActivateDialog(QWidget *dialog);
    void refreshCaptureRuntimeInfo();
    void refreshCaptureDeviceProps(bool throttleDeviceProps);
    void ensureDeviceCapabilityCache(int deviceIndex);
    void invalidateDeviceCapabilityCache();
    void updateCapabilityLabel();
    void refreshCaptureInfoFromSdkAndRuntime(bool throttleDeviceProps);
    void refreshDisplayInfoFromFrame(const QImage &img);
    void refreshDisplayInfoFromCurrentState();
    void refreshSignalInfoDialog();
    void refreshDisplayInfoDialog();
    void setupPreviewWindow();
    void setupRuntimeStatusTimer();
    void setupDebugDock();
    void setupProcAmpAction();
    void setupBackendControls();
    void setupPreviewBitDepthControls();
    int selectedPreviewBitDepthMode() const;
    QString selectedPreviewBitDepthText() const;
    void applyPreviewSettingsToActiveSession();
    void refreshPixelFormatOptions(bool showFailurePrompt = false);
    void notifyPixelFormatEnumerationFailure(int backend);
    void initializeDeviceList();
    void initializeGpuList();
    void setupConnections();
    void logStartupInfo();
    void initializeAiModule();
    QString findDefaultAiModelPath() const;
    QString findDefaultAiTestImagePath() const;
    void runAiSmokeTest(const QString &imagePath);
    void resetRuntimeTracking();
    void clearPreviewSurface();
    void closeCaptureSession();
    bool showCaptureErrorAndClose(const QString &action, gcap_status_t st, const char *apiName = nullptr);
    void stopRecordingSession(bool showSummary);
    QString buildRecordingPath(const QDateTime &now) const;
    void applySelectedRecordingAudioDevice();
    void updateFrameSourceState(uint64_t ptsNs, int width, int height, uint64_t &lastPtsTracker);
    void dispatchFrameImage(const QImage &img);
    void refreshFrameDependentUi(const QImage &img);
    void logFramePacketIfNeeded(const gcap_frame_packet_t &pkt);
    QString buildSnapshotPath() const;
    QString buildSnapshotBasePath() const;
    bool saveSnapshotImage(QString *outPath, const QString &fullPath = QString());
    bool saveSceneExports(const QString &basePath, gcap_snapshot_export_result_t *result);

signals:
    void sigFrame(const QImage &);
};
#endif // MAINWINDOW_H
