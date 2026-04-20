#pragma once

#include <QLibrary>
#include <QString>
#include <memory>

class AiModuleLoader
{
public:
    struct FaceResult
    {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        float score = 0.0f;
    };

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
    bool runBgraTest(const unsigned char *data, int width, int height, int stride);
    int lastFaceCount() const;
    bool lastFace(int index, FaceResult &outFace) const;
    bool ortEnabled() const;
    int activeBackend() const;
    QString moduleLastError() const;
    QString modelIoReport() const;
    QString lastRunReport() const;

private:
    struct GaiFacePod
    {
        float x;
        float y;
        float w;
        float h;
        float score;
    };

    using FnGetVersionString = const char* (*)();
    using FnGetBuildInfoString = const char* (*)();
    using FnCreate = void* (*)();
    using FnDestroy = void (*)(void*);
    using FnInitialize = int (*)(void*, int);
    using FnLoadModel = int (*)(void*, const wchar_t*);
    using FnRunBgraTest = int (*)(void*, const unsigned char*, int, int, int);
    using FnGetLastFaceCount = int (*)(void*);
    using FnGetLastFace = int (*)(void*, int, GaiFacePod*);
    using FnGetActiveBackend = int (*)(void*);
    using FnIsOrtEnabled = int (*)(void*);
    using FnGetLastError = const char* (*)(void*);
    using FnGetModelIoReport = const char* (*)(void*);
    using FnGetLastRunReport = const char* (*)(void*);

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
    FnRunBgraTest fnRunBgraTest_ = nullptr;
    FnGetLastFaceCount fnGetLastFaceCount_ = nullptr;
    FnGetLastFace fnGetLastFace_ = nullptr;
    FnGetActiveBackend fnGetActiveBackend_ = nullptr;
    FnIsOrtEnabled fnIsOrtEnabled_ = nullptr;
    FnGetLastError fnGetLastError_ = nullptr;
    FnGetModelIoReport fnGetModelIoReport_ = nullptr;
    FnGetLastRunReport fnGetLastRunReport_ = nullptr;
};
