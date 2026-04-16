#pragma once

#include <QLibrary>
#include <QString>
#include <memory>

class AiModuleLoader
{
public:
    AiModuleLoader();
    ~AiModuleLoader();

    bool load(const QString &path = QString());
    void unload();

    bool isLoaded() const;
    QString lastError() const;
    QString versionString() const;
    QString buildInfoString() const;

    bool createInstance();
    void destroyInstance();
    bool initialize(int backend);
    bool loadModel(const QString &modelPath);
    bool ortEnabled() const;
    int activeBackend() const;
    QString moduleLastError() const;

private:
    using FnGetVersionString = const char* (*)();
    using FnGetBuildInfoString = const char* (*)();
    using FnCreate = void* (*)();
    using FnDestroy = void (*)(void*);
    using FnInitialize = int (*)(void*, int);
    using FnLoadModel = int (*)(void*, const wchar_t*);
    using FnGetActiveBackend = int (*)(void*);
    using FnIsOrtEnabled = int (*)(void*);
    using FnGetLastError = const char* (*)(void*);

    bool resolveSymbols();

    QLibrary lib_;
    QString lastError_;
    void *handle_ = nullptr;

    FnGetVersionString fnGetVersionString_ = nullptr;
    FnGetBuildInfoString fnGetBuildInfoString_ = nullptr;
    FnCreate fnCreate_ = nullptr;
    FnDestroy fnDestroy_ = nullptr;
    FnInitialize fnInitialize_ = nullptr;
    FnLoadModel fnLoadModel_ = nullptr;
    FnGetActiveBackend fnGetActiveBackend_ = nullptr;
    FnIsOrtEnabled fnIsOrtEnabled_ = nullptr;
    FnGetLastError fnGetLastError_ = nullptr;
};
