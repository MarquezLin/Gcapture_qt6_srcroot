#pragma once

#include <QImage>
#include <QMetaType>
#include <QObject>
#include <QRectF>
#include <QSize>
#include <QThread>
#include <QVector>
#include <atomic>

class AiModuleLoader;

struct AiDetection
{
    QRectF box; // In source frame pixels.
    float score = 0.0f;
};
Q_DECLARE_METATYPE(AiDetection)
Q_DECLARE_METATYPE(QVector<AiDetection>)

// Runs face detection on live frames on its own thread so inference never
// blocks the UI. It holds at most one frame: tryAnalyze() refuses a frame while
// the previous one is still running, so callers drop frames instead of queuing
// them and the overlay always shows the newest result.
class AiFrameAnalyzer final : public QObject
{
    Q_OBJECT

public:
    // `module` must outlive this object and must not be used by anyone else
    // while the analyzer exists.
    explicit AiFrameAnalyzer(AiModuleLoader *module);
    ~AiFrameAnalyzer() override;

    // Called on the UI thread. `generation` comes back with the result so the
    // caller can drop results that belong to a capture session it has reset.
    bool tryAnalyze(const QImage &frame, quint64 generation);
    bool isBusy() const { return busy_.load(std::memory_order_acquire); }

signals:
    void analyzed(const QVector<AiDetection> &detections,
                  const QSize &frameSize,
                  qint64 elapsedMs,
                  quint64 generation,
                  const QString &error);

private:
    void analyze(const QImage &frame, quint64 generation);

    AiModuleLoader *module_ = nullptr;
    QThread thread_;
    QObject *worker_ = nullptr; // Lives on thread_; analyze() runs in its context.
    std::atomic_bool busy_{false};
};
