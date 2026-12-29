#include "mainwindow.h"
#include "ai/ai_frame_analyzer.h"
#include "ai/ai_module_loader.h"
#include "previewwindow.h"
#include "./ui_mainwindow.h"
#if defined(_WIN32) && defined(QT6_VIEWER_ENABLE_GVFG_BACKEND)
#include "gvfg/gvfg_source.h"
#endif

#include <QAction>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QMenu>
#include <QRegularExpression>
#include <QStringList>

void MainWindow::initializeAiModule()
{
    aiModule_ = std::make_unique<AiModuleLoader>();
    if (!aiModule_->load())
    {
        postLog(QStringLiteral("[AI] load gai.dll failed: %1").arg(aiModule_->lastError()), true);
        return;
    }

    postLog(QStringLiteral("[AI] module loaded: %1").arg(aiModule_->versionString()));
    const QString buildInfo = aiModule_->buildInfoString();
    if (!buildInfo.isEmpty())
        postLog(QStringLiteral("[AI] build: %1").arg(buildInfo));

    if (!aiModule_->createInstance())
    {
        postLog(QStringLiteral("[AI] create instance failed: %1").arg(aiModule_->lastError()), true);
        return;
    }

    if (!aiModule_->initialize(0))
    {
        postLog(QStringLiteral("[AI] initialize failed: %1").arg(aiModule_->lastError()), true);
        return;
    }

    postLog(QStringLiteral("[AI] initialize OK. backend=%1 ort=%2")
                .arg(aiModule_->activeBackend())
                .arg(aiModule_->ortEnabled() ? QStringLiteral("ON") : QStringLiteral("OFF")));

    const QString aiLastError = aiModule_->moduleLastError();
    if (!aiLastError.isEmpty())
        postLog(QStringLiteral("[AI] note: %1").arg(aiLastError));

    const QString modelPath = findDefaultAiModelPath();
    if (modelPath.isEmpty())
    {
        postLog(QStringLiteral("[AI] no default model found. Put an .onnx file at ./models/face_detection_yunet_2023mar.onnx or set GAI_MODEL_PATH."));
        return;
    }

    if (!aiModule_->loadModel(modelPath))
    {
        postLog(QStringLiteral("[AI] load model failed: %1").arg(aiModule_->lastError()), true);
        return;
    }

    postLog(QStringLiteral("[AI] load model OK: %1").arg(modelPath));
    aiAnalyzer_ = std::make_unique<AiFrameAnalyzer>(aiModule_.get());
    connect(aiAnalyzer_.get(), &AiFrameAnalyzer::analyzed, this, &MainWindow::onAiAnalyzed);
    const QString modelIoReport = aiModule_->modelIoReport();
    if (!modelIoReport.isEmpty())
    {
        const QStringList lines = modelIoReport.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
        for (const QString &line : lines)
            postLog(QStringLiteral("[AI] %1").arg(line.trimmed()));
    }

    const QString testImagePath = findDefaultAiTestImagePath();
    if (testImagePath.isEmpty())
    {
        postLog(QStringLiteral("[AI] no default test image found. Put a BGRA-readable image at ./models/face_test.jpg or set GAI_TEST_IMAGE_PATH."));
        return;
    }

    runAiSmokeTest(testImagePath);
}

QString MainWindow::findDefaultAiModelPath() const
{
    const QString envPath = qEnvironmentVariable("GAI_MODEL_PATH");
    if (!envPath.isEmpty() && QFileInfo::exists(envPath))
        return QDir::cleanPath(envPath);

    const QDir appDir(QCoreApplication::applicationDirPath());
    const QStringList candidates = {
        QStringLiteral("models/face_detection_yunet_2023mar.onnx"),
        QStringLiteral("models/face_detection_yunet_2022mar.onnx"),
        QStringLiteral("models/face_detector.onnx"),
        QStringLiteral("models/model.onnx")};

    for (const QString &rel : candidates)
    {
        const QString abs = appDir.filePath(rel);
        if (QFileInfo::exists(abs))
            return abs;
    }
    return QString();
}

QString MainWindow::findDefaultAiTestImagePath() const
{
    const QString envPath = qEnvironmentVariable("GAI_TEST_IMAGE_PATH");
    if (!envPath.isEmpty() && QFileInfo::exists(envPath))
        return QDir::cleanPath(envPath);

    const QDir appDir(QCoreApplication::applicationDirPath());
    const QStringList candidates = {
        QStringLiteral("models/face_test.png"),
        QStringLiteral("models/face_test.jpg"),
        QStringLiteral("models/face_test.jpeg"),
        QStringLiteral("models/test.jpg"),
        QStringLiteral("models/test.png")};

    for (const QString &rel : candidates)
    {
        const QString abs = appDir.filePath(rel);
        if (QFileInfo::exists(abs))
            return abs;
    }
    return QString();
}

void MainWindow::runAiSmokeTest(const QString &imagePath)
{
    if (!aiModule_)
        return;

    QImage img(imagePath);
    if (img.isNull())
    {
        postLog(QStringLiteral("[AI] test image load failed: %1").arg(imagePath), true);
        return;
    }

    QImage bgra = img.convertToFormat(QImage::Format_ARGB32);
    if (!aiModule_->runBgraTest(bgra.constBits(), bgra.width(), bgra.height(), bgra.bytesPerLine()))
    {
        postLog(QStringLiteral("[AI] test image inference failed: %1").arg(aiModule_->lastError()), true);
        const QString runReport = aiModule_->lastRunReport();
        if (!runReport.isEmpty())
        {
            const QStringList lines = runReport.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
            for (const QString &line : lines)
                postLog(QStringLiteral("[AI] %1").arg(line.trimmed()));
            postLog(QStringLiteral("[AI] raw outputs collected."));
        }
        return;
    }

    const QString runReport = aiModule_->lastRunReport();
    if (!runReport.isEmpty())
    {
        const QStringList lines = runReport.split(QRegularExpression(QStringLiteral("[\r\n]+")), Qt::SkipEmptyParts);
        for (const QString &line : lines)
            postLog(QStringLiteral("[AI] %1").arg(line.trimmed()));
        postLog(QStringLiteral("[AI] raw outputs collected."));
    }

    const int faceCount = aiModule_->lastFaceCount();
    postLog(QStringLiteral("[AI] test image inference OK: %1 | faces=%2")
                .arg(imagePath)
                .arg(faceCount));

    for (int i = 0; i < faceCount; ++i)
    {
        AiModuleLoader::FaceResult face;
        if (!aiModule_->lastFace(i, face))
            continue;
        postLog(QStringLiteral("[AI] face[%1]: x=%2 y=%3 w=%4 h=%5 score=%6")
                    .arg(i)
                    .arg(QString::number(face.x, 'f', 1))
                    .arg(QString::number(face.y, 'f', 1))
                    .arg(QString::number(face.w, 'f', 1))
                    .arg(QString::number(face.h, 'f', 1))
                    .arg(QString::number(face.score, 'f', 3)));
    }
}

void MainWindow::setupAiDetectAction()
{
    if (aiDetectAction_ || !ui->menuView)
        return;

    aiDetectAction_ = ui->menuView->addAction(tr("AI Face Detection"));
    aiDetectAction_->setCheckable(true);
    aiDetectAction_->setChecked(false);
    aiDetectAction_->setEnabled(aiAnalyzer_ != nullptr);
    if (!aiAnalyzer_)
        aiDetectAction_->setToolTip(tr("The AI module or face model did not load; see the debug log."));
    connect(aiDetectAction_, &QAction::toggled, this, &MainWindow::setAiDetectionEnabled);
}

void MainWindow::setAiDetectionEnabled(bool enabled)
{
    if (enabled && !aiAnalyzer_)
        enabled = false;
    if (aiDetectEnabled_ == enabled)
        return;

    aiDetectEnabled_ = enabled;
    resetAiDetection();
    postLog(QStringLiteral("[AI] live face detection %1").arg(enabled ? QStringLiteral("ON") : QStringLiteral("OFF")));
    if (enabled)
        requestNextAiFrame();
}

void MainWindow::resetAiDetection()
{
    // Results already in flight carry the old generation and are dropped.
    ++aiGeneration_;
    aiWarningLogged_ = false;
    aiStatsFrames_ = 0;
    aiStatsInferenceMs_ = 0;
    aiStatsWindowStartMs_ = QDateTime::currentMSecsSinceEpoch();
    if (previewWindow_)
        previewWindow_->clearDetections();
}

void MainWindow::requestNextAiFrame()
{
#if defined(_WIN32) && defined(QT6_VIEWER_ENABLE_GVFG_BACKEND)
    // GVFG converts a frame only when asked, so ask for one each time the
    // analyzer becomes idle. DirectShow already delivers every frame as BGRA.
    if (aiDetectEnabled_ && gvfg_ && gvfg_->isRunning())
        gvfg_->requestAnalysisFrame();
#endif
}

void MainWindow::onAiFrame(const QImage &image)
{
    if (!aiDetectEnabled_)
        return;

    if (image.isNull())
    {
        if (!aiWarningLogged_)
        {
            aiWarningLogged_ = true;
            postLog(QStringLiteral("[AI] live frame cannot be converted to BGRA for the current pixel format; detection paused until the next start."), true);
        }
        return;
    }
    submitAiFrame(image);
}

void MainWindow::submitAiFrame(const QImage &frame)
{
    if (!aiDetectEnabled_ || !aiAnalyzer_ || frame.isNull())
        return;
    // A busy analyzer drops the frame; the newest frame wins next time.
    aiAnalyzer_->tryAnalyze(frame, aiGeneration_);
}

void MainWindow::onAiAnalyzed(const QVector<AiDetection> &detections, const QSize &frameSize,
                              qint64 elapsedMs, quint64 generation, const QString &error)
{
    if (generation == aiGeneration_ && aiDetectEnabled_)
    {
        if (!error.isEmpty())
        {
            if (!aiWarningLogged_)
            {
                aiWarningLogged_ = true;
                postLog(QStringLiteral("[AI] live inference failed: %1 (further failures are not logged until the next start)").arg(error), true);
            }
        }
        else
        {
            if (previewWindow_)
                previewWindow_->setDetections(detections, frameSize);

            ++aiStatsFrames_;
            aiStatsInferenceMs_ += elapsedMs;
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 windowMs = now - aiStatsWindowStartMs_;
            if (windowMs >= 5000)
            {
                postLog(QStringLiteral("[AI] live: %1 frames in %2 s (%3 fps), inference avg %4 ms, %5x%6, faces=%7")
                            .arg(aiStatsFrames_)
                            .arg(windowMs / 1000.0, 0, 'f', 1)
                            .arg(aiStatsFrames_ * 1000.0 / windowMs, 0, 'f', 1)
                            .arg(aiStatsInferenceMs_ / static_cast<double>(aiStatsFrames_), 0, 'f', 1)
                            .arg(frameSize.width())
                            .arg(frameSize.height())
                            .arg(detections.size()));
                aiStatsFrames_ = 0;
                aiStatsInferenceMs_ = 0;
                aiStatsWindowStartMs_ = now;
            }
        }
    }

    requestNextAiFrame();
}
