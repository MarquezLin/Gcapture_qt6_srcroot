#pragma once

#include <QString>

class QLibrary;

class AiModuleLoader
{
public:
    AiModuleLoader();
    ~AiModuleLoader();

    bool load(QString *outMessage = nullptr);
    void unload();

    bool isLoaded() const;
    bool initialize(int backend, QString *outMessage = nullptr);
    QString versionString() const;

private:
    struct Api;
    Api *api_ = nullptr;
    QLibrary *library_ = nullptr;
    void *handle_ = nullptr;
};
