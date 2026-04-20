#include "ai_module_loader.h"

#include <QCoreApplication>
#include <QDir>
#include <QString>

AiModuleLoader::AiModuleLoader() = default;
AiModuleLoader::~AiModuleLoader()
{
    unload();
}

bool AiModuleLoader::load(const QString &path)
{
    unload();

    QString finalPath = path;
    if (finalPath.isEmpty())
    {
#ifdef Q_OS_WIN
        finalPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("gai.dll"));
#else
        finalPath = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("libgai.so"));
#endif
    }

    lib_.setFileName(finalPath);
    if (!lib_.load())
    {
        lastError_ = lib_.errorString();
        return false;
    }

    if (!resolveSymbols())
    {
        lib_.unload();
        return false;
    }

    return true;
}

void AiModuleLoader::unload()
{
    destroyInstance();
    if (lib_.isLoaded())
        lib_.unload();
    lastError_.clear();
    fnGetVersionString_ = nullptr;
    fnGetBuildInfoString_ = nullptr;
    fnCreate_ = nullptr;
    fnDestroy_ = nullptr;
    fnInitialize_ = nullptr;
    fnLoadModel_ = nullptr;
    fnRunBgraTest_ = nullptr;
    fnGetLastFaceCount_ = nullptr;
    fnGetLastFace_ = nullptr;
    fnGetActiveBackend_ = nullptr;
    fnIsOrtEnabled_ = nullptr;
    fnGetLastError_ = nullptr;
    fnGetModelIoReport_ = nullptr;
    fnGetLastRunReport_ = nullptr;
}

bool AiModuleLoader::isLoaded() const
{
    return lib_.isLoaded();
}

QString AiModuleLoader::lastError() const
{
    return lastError_;
}

QString AiModuleLoader::versionString() const
{
    return fnGetVersionString_ ? QString::fromUtf8(fnGetVersionString_()) : QString();
}

QString AiModuleLoader::buildInfoString() const
{
    return fnGetBuildInfoString_ ? QString::fromUtf8(fnGetBuildInfoString_()) : QString();
}

bool AiModuleLoader::createInstance()
{
    if (!fnCreate_)
    {
        lastError_ = QStringLiteral("gai_create symbol is missing");
        return false;
    }
    handle_ = fnCreate_();
    if (!handle_)
    {
        lastError_ = QStringLiteral("gai_create failed");
        return false;
    }
    return true;
}

void AiModuleLoader::destroyInstance()
{
    if (handle_ && fnDestroy_)
        fnDestroy_(handle_);
    handle_ = nullptr;
}

bool AiModuleLoader::initialize(int backend)
{
    if (!handle_ || !fnInitialize_)
    {
        lastError_ = QStringLiteral("AI module is not ready for initialize");
        return false;
    }

    const int st = fnInitialize_(handle_, backend);
    if (st != 0)
    {
        lastError_ = moduleLastError();
        if (lastError_.isEmpty())
            lastError_ = QStringLiteral("gai_initialize failed: %1").arg(st);
        return false;
    }
    return true;
}

bool AiModuleLoader::loadModel(const QString &modelPath)
{
    if (!handle_ || !fnLoadModel_)
    {
        lastError_ = QStringLiteral("AI module is not ready for loadModel");
        return false;
    }

    const std::wstring ws = modelPath.toStdWString();
    const int st = fnLoadModel_(handle_, ws.c_str());
    if (st != 0)
    {
        lastError_ = moduleLastError();
        if (lastError_.isEmpty())
            lastError_ = QStringLiteral("gai_load_model failed: %1").arg(st);
        return false;
    }
    return true;
}

bool AiModuleLoader::runBgraTest(const unsigned char *data, int width, int height, int stride)
{
    if (!handle_ || !fnRunBgraTest_)
    {
        lastError_ = QStringLiteral("AI module is not ready for runBgraTest");
        return false;
    }

    const int st = fnRunBgraTest_(handle_, data, width, height, stride);
    if (st != 0)
    {
        lastError_ = moduleLastError();
        if (lastError_.isEmpty())
            lastError_ = QStringLiteral("gai_run_bgra_test failed: %1").arg(st);
        return false;
    }
    return true;
}

int AiModuleLoader::lastFaceCount() const
{
    return (handle_ && fnGetLastFaceCount_) ? fnGetLastFaceCount_(handle_) : -1;
}

bool AiModuleLoader::lastFace(int index, FaceResult &outFace) const
{
    if (!handle_ || !fnGetLastFace_)
        return false;
    GaiFacePod pod{};
    const int st = fnGetLastFace_(handle_, index, &pod);
    if (st != 0)
        return false;
    outFace.x = pod.x;
    outFace.y = pod.y;
    outFace.w = pod.w;
    outFace.h = pod.h;
    outFace.score = pod.score;
    return true;
}

bool AiModuleLoader::ortEnabled() const
{
    return (handle_ && fnIsOrtEnabled_) ? (fnIsOrtEnabled_(handle_) != 0) : false;
}

int AiModuleLoader::activeBackend() const
{
    return (handle_ && fnGetActiveBackend_) ? fnGetActiveBackend_(handle_) : -1;
}

QString AiModuleLoader::moduleLastError() const
{
    return (handle_ && fnGetLastError_) ? QString::fromUtf8(fnGetLastError_(handle_)) : QString();
}

QString AiModuleLoader::modelIoReport() const
{
    return (handle_ && fnGetModelIoReport_) ? QString::fromUtf8(fnGetModelIoReport_(handle_)) : QString();
}

QString AiModuleLoader::lastRunReport() const
{
    return (handle_ && fnGetLastRunReport_) ? QString::fromUtf8(fnGetLastRunReport_(handle_)) : QString();
}

bool AiModuleLoader::resolveSymbols()
{
    fnGetVersionString_ = reinterpret_cast<FnGetVersionString>(lib_.resolve("gai_get_version_string"));
    fnGetBuildInfoString_ = reinterpret_cast<FnGetBuildInfoString>(lib_.resolve("gai_get_build_info_string"));
    fnCreate_ = reinterpret_cast<FnCreate>(lib_.resolve("gai_create"));
    fnDestroy_ = reinterpret_cast<FnDestroy>(lib_.resolve("gai_destroy"));
    fnInitialize_ = reinterpret_cast<FnInitialize>(lib_.resolve("gai_initialize"));
    fnLoadModel_ = reinterpret_cast<FnLoadModel>(lib_.resolve("gai_load_model"));
    fnRunBgraTest_ = reinterpret_cast<FnRunBgraTest>(lib_.resolve("gai_run_bgra_test"));
    fnGetLastFaceCount_ = reinterpret_cast<FnGetLastFaceCount>(lib_.resolve("gai_get_last_face_count"));
    fnGetLastFace_ = reinterpret_cast<FnGetLastFace>(lib_.resolve("gai_get_last_face"));
    fnGetActiveBackend_ = reinterpret_cast<FnGetActiveBackend>(lib_.resolve("gai_get_active_backend"));
    fnIsOrtEnabled_ = reinterpret_cast<FnIsOrtEnabled>(lib_.resolve("gai_is_ort_enabled"));
    fnGetLastError_ = reinterpret_cast<FnGetLastError>(lib_.resolve("gai_get_last_error"));
    fnGetModelIoReport_ = reinterpret_cast<FnGetModelIoReport>(lib_.resolve("gai_get_model_io_report"));
    fnGetLastRunReport_ = reinterpret_cast<FnGetLastRunReport>(lib_.resolve("gai_get_last_run_report"));

    if (!fnGetVersionString_ || !fnGetBuildInfoString_ || !fnCreate_ || !fnDestroy_ ||
        !fnInitialize_ || !fnLoadModel_ || !fnRunBgraTest_ || !fnGetLastFaceCount_ || !fnGetLastFace_ ||
        !fnGetActiveBackend_ || !fnIsOrtEnabled_ || !fnGetLastError_ || !fnGetModelIoReport_ || !fnGetLastRunReport_)
    {
        lastError_ = QStringLiteral("Failed to resolve one or more gai symbols from %1").arg(lib_.fileName());
        return false;
    }
    return true;
}
