#include "ai_module_loader.h"

#include <QLibrary>
#include <QString>

namespace
{
using FnGetVersionString = const char *(*)();
using FnCreate = void *(*)();
using FnDestroy = void (*)(void *);
using FnInitialize = int (*)(void *, int);
using FnGetLastError = const char *(*)(void *);

struct ApiResolved
{
    FnGetVersionString getVersionString = nullptr;
    FnCreate create = nullptr;
    FnDestroy destroy = nullptr;
    FnInitialize initialize = nullptr;
    FnGetLastError getLastError = nullptr;
};

static QString errFromHandle(ApiResolved &api, void *handle)
{
    if (!api.getLastError || !handle)
        return QStringLiteral("Unknown AI module error");
    const char *msg = api.getLastError(handle);
    return msg ? QString::fromUtf8(msg) : QStringLiteral("Unknown AI module error");
}
} // namespace

struct AiModuleLoader::Api
{
    ApiResolved fns;
};

AiModuleLoader::AiModuleLoader()
    : api_(new Api()), library_(new QLibrary(QStringLiteral("gai")))
{
}

AiModuleLoader::~AiModuleLoader()
{
    unload();
    delete library_;
    delete api_;
}

bool AiModuleLoader::load(QString *outMessage)
{
    if (library_->isLoaded())
    {
        if (outMessage)
            *outMessage = QStringLiteral("AI module already loaded.");
        return true;
    }

    if (!library_->load())
    {
        if (outMessage)
            *outMessage = QStringLiteral("load gai.dll failed: %1").arg(library_->errorString());
        return false;
    }

    api_->fns.getVersionString = reinterpret_cast<FnGetVersionString>(library_->resolve("gai_get_version_string"));
    api_->fns.create = reinterpret_cast<FnCreate>(library_->resolve("gai_create"));
    api_->fns.destroy = reinterpret_cast<FnDestroy>(library_->resolve("gai_destroy"));
    api_->fns.initialize = reinterpret_cast<FnInitialize>(library_->resolve("gai_initialize"));
    api_->fns.getLastError = reinterpret_cast<FnGetLastError>(library_->resolve("gai_get_last_error"));

    if (!api_->fns.getVersionString || !api_->fns.create || !api_->fns.destroy ||
        !api_->fns.initialize || !api_->fns.getLastError)
    {
        if (outMessage)
            *outMessage = QStringLiteral("resolve gai exports failed.");
        unload();
        return false;
    }

    handle_ = api_->fns.create();
    if (!handle_)
    {
        if (outMessage)
            *outMessage = QStringLiteral("gai_create failed.");
        unload();
        return false;
    }

    if (outMessage)
        *outMessage = QStringLiteral("AI module loaded: %1").arg(versionString());
    return true;
}

void AiModuleLoader::unload()
{
    if (api_ && api_->fns.destroy && handle_)
    {
        api_->fns.destroy(handle_);
        handle_ = nullptr;
    }

    if (api_)
        api_->fns = {};

    if (library_ && library_->isLoaded())
        library_->unload();
}

bool AiModuleLoader::isLoaded() const
{
    return library_ && library_->isLoaded() && handle_;
}

bool AiModuleLoader::initialize(int backend, QString *outMessage)
{
    if (!isLoaded() || !api_ || !api_->fns.initialize)
    {
        if (outMessage)
            *outMessage = QStringLiteral("AI module is not loaded.");
        return false;
    }

    const int st = api_->fns.initialize(handle_, backend);
    if (st != 0)
    {
        if (outMessage)
            *outMessage = QStringLiteral("gai_initialize failed: %1").arg(errFromHandle(api_->fns, handle_));
        return false;
    }

    if (outMessage)
        *outMessage = QStringLiteral("AI module initialized. backend=%1").arg(backend);
    return true;
}

QString AiModuleLoader::versionString() const
{
    if (!api_ || !api_->fns.getVersionString)
        return QStringLiteral("unknown");
    const char *s = api_->fns.getVersionString();
    return s ? QString::fromUtf8(s) : QStringLiteral("unknown");
}
