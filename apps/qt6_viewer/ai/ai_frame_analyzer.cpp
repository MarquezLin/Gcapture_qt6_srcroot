#include "ai/ai_frame_analyzer.h"
#include "ai/ai_module_loader.h"

#include <QElapsedTimer>

AiFrameAnalyzer::AiFrameAnalyzer(AiModuleLoader *module)
    : module_(module)
{
    qRegisterMetaType<AiDetection>();
    qRegisterMetaType<QVector<AiDetection>>();

    thread_.setObjectName(QStringLiteral("AiFrameAnalyzer"));
    worker_ = new QObject;
    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    thread_.start();
}

AiFrameAnalyzer::~AiFrameAnalyzer()
{
    // Lets a running inference finish, then deletes the worker on its thread.
    thread_.quit();
    thread_.wait();
}

bool AiFrameAnalyzer::tryAnalyze(const QImage &frame, quint64 generation)
{
    if (!module_ || frame.isNull())
        return false;

    bool expected = false;
    if (!busy_.compare_exchange_strong(expected, true, std::memory_order_acq_rel))
        return false;

    QMetaObject::invokeMethod(
        worker_, [this, frame, generation]() { analyze(frame, generation); }, Qt::QueuedConnection);
    return true;
}

void AiFrameAnalyzer::analyze(const QImage &frame, quint64 generation)
{
    // gai reads BGRA bytes; QImage::Format_ARGB32 is BGRA in memory on Windows.
    const QImage bgra = frame.format() == QImage::Format_ARGB32 || frame.format() == QImage::Format_RGB32
                            ? frame
                            : frame.convertToFormat(QImage::Format_ARGB32);

    QVector<AiDetection> detections;
    QString error;
    QElapsedTimer timer;
    timer.start();
    if (module_->runBgraTest(bgra.constBits(), bgra.width(), bgra.height(), static_cast<int>(bgra.bytesPerLine())))
    {
        const int count = module_->lastFaceCount();
        detections.reserve(count);
        for (int i = 0; i < count; ++i)
        {
            AiModuleLoader::FaceResult face;
            if (!module_->lastFace(i, face))
                continue;
            detections.push_back({QRectF(face.x, face.y, face.w, face.h), face.score});
        }
    }
    else
    {
        error = module_->lastError();
    }
    const qint64 elapsedMs = timer.elapsed();

    busy_.store(false, std::memory_order_release);
    emit analyzed(detections, bgra.size(), elapsedMs, generation, error);
}
