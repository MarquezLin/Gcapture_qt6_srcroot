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
    fnGetActiveBackend_ = nullptr;
    fnIsOrtEnabled_ = nullptr;
    fnGetLastError_ = nullptr;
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

    const std::wstring wpath = modelPath.toStdWString();
    const int st = fnLoadModel_(handle_, wpath.c_str());
    if (st != 0)
    {
        lastError_ = moduleLastError();
        if (lastError_.isEmpty())
            lastError_ = QStringLiteral("gai_load_model failed: %1").arg(st);
        return false;
    }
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

bool AiModuleLoader::resolveSymbols()
{
    fnGetVersionString_ = reinterpret_cast<FnGetVersionString>(lib_.resolve("gai_get_version_string"));
    fnGetBuildInfoString_ = reinterpret_cast<FnGetBuildInfoString>(lib_.resolve("gai_get_build_info_string"));
    fnCreate_ = reinterpret_cast<FnCreate>(lib_.resolve("gai_create"));
    fnDestroy_ = reinterpret_cast<FnDestroy>(lib_.resolve("gai_destroy"));
    fnInitialize_ = reinterpret_cast<FnInitialize>(lib_.resolve("gai_initialize"));
    fnLoadModel_ = reinterpret_cast<FnLoadModel>(lib_.resolve("gai_load_model"));
    fnGetActiveBackend_ = reinterpret_cast<FnGetActiveBackend>(lib_.resolve("gai_get_active_backend"));
    fnIsOrtEnabled_ = reinterpret_cast<FnIsOrtEnabled>(lib_.resolve("gai_is_ort_enabled"));
    fnGetLastError_ = reinterpret_cast<FnGetLastError>(lib_.resolve("gai_get_last_error"));

    if (!fnGetVersionString_ || !fnGetBuildInfoString_ || !fnCreate_ || !fnDestroy_ ||
        !fnInitialize_ || !fnLoadModel_ || !fnGetActiveBackend_ || !fnIsOrtEnabled_ || !fnGetLastError_)
    {
        lastError_ = QStringLiteral("Failed to resolve one or more gai symbols from %1").arg(lib_.fileName());
        return false;
    }
    return true;
}
