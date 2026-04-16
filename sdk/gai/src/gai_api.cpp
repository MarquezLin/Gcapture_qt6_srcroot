#include "gai.h"

#include <memory>
#include <mutex>
#include <sstream>
#include <string>

#if defined(GAI_ENABLE_ORT)
#include <onnxruntime_cxx_api.h>
#endif

#if defined(GAI_ENABLE_ORT)
  #if defined(__has_include)
    #if __has_include(<dml_provider_factory.h>)
      #include <dml_provider_factory.h>
      #define GAI_HAS_DML_PROVIDER_HEADER 1
    #elif __has_include(<onnxruntime/core/providers/dml/dml_provider_factory.h>)
      #include <onnxruntime/core/providers/dml/dml_provider_factory.h>
      #define GAI_HAS_DML_PROVIDER_HEADER 1
    #endif
  #endif
#endif

namespace
{
    static std::string narrow_from_wide(const std::wstring &ws)
    {
        if (ws.empty())
            return {};
        std::string out;
        out.reserve(ws.size());
        for (wchar_t ch : ws)
        {
            if (ch >= 0 && ch <= 0x7F)
                out.push_back(static_cast<char>(ch));
            else
                out.push_back('?');
        }
        return out;
    }

    static std::string buildInfoString()
    {
        std::ostringstream oss;
        oss << "gai 1.1.0 | ORT=";
    #if defined(GAI_ENABLE_ORT)
        oss << "ON";
    #else
        oss << "OFF";
    #endif
        oss << " | DML=";
    #if defined(GAI_HAS_DML_PROVIDER_HEADER)
        oss << "ON";
    #else
        oss << "OFF";
    #endif
        return oss.str();
    }

    struct GaiInstance
    {
        std::mutex mutex;
        int requestedBackend = GAI_BACKEND_CPU;
        int activeBackend = GAI_BACKEND_CPU;
        bool initialized = false;
        bool ortEnabled = false;
        std::string lastError;

    #if defined(GAI_ENABLE_ORT)
        std::unique_ptr<Ort::Env> env;
        std::unique_ptr<Ort::SessionOptions> sessionOptions;
        std::unique_ptr<Ort::Session> session;
    #endif

        void setError(const std::string &msg)
        {
            lastError = msg;
        }
    };

    static constexpr const char *kVersionString = "gai 1.1.0";
    static const std::string kBuildInfoString = buildInfoString();
}

extern "C" GAI_API const char* gai_get_version_string(void)
{
    return kVersionString;
}

extern "C" GAI_API const char* gai_get_build_info_string(void)
{
    return kBuildInfoString.c_str();
}

extern "C" GAI_API gai_handle gai_create(void)
{
    try
    {
        return new GaiInstance();
    }
    catch (...)
    {
        return nullptr;
    }
}

extern "C" GAI_API void gai_destroy(gai_handle h)
{
    delete static_cast<GaiInstance *>(h);
}

extern "C" GAI_API int gai_initialize(gai_handle h, int backend)
{
    if (!h)
        return GAI_STATUS_INVALID_ARG;

    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    inst->requestedBackend = backend;
    inst->activeBackend = GAI_BACKEND_CPU;
    inst->initialized = false;
    inst->ortEnabled = false;
    inst->lastError.clear();

#if defined(GAI_ENABLE_ORT)
    try
    {
        inst->env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "gai");
        inst->sessionOptions = std::make_unique<Ort::SessionOptions>();
        inst->sessionOptions->SetIntraOpNumThreads(1);
        inst->sessionOptions->SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_EXTENDED);

        if (backend == GAI_BACKEND_DIRECTML)
        {
        #if defined(GAI_HAS_DML_PROVIDER_HEADER)
            Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_DML(*inst->sessionOptions, 0));
            inst->activeBackend = GAI_BACKEND_DIRECTML;
        #else
            inst->setError("DirectML provider header/library not enabled in gai build. Fallback to CPU.");
            inst->activeBackend = GAI_BACKEND_CPU;
        #endif
        }

        inst->ortEnabled = true;
        inst->initialized = true;
        return GAI_STATUS_OK;
    }
    catch (const Ort::Exception &e)
    {
        inst->setError(std::string("ONNX Runtime initialize failed: ") + e.what());
        inst->env.reset();
        inst->sessionOptions.reset();
        inst->session.reset();
        return GAI_STATUS_RUNTIME_ERROR;
    }
    catch (const std::exception &e)
    {
        inst->setError(std::string("AI initialize failed: ") + e.what());
        inst->env.reset();
        inst->sessionOptions.reset();
        inst->session.reset();
        return GAI_STATUS_RUNTIME_ERROR;
    }
#else
    (void)backend;
    inst->setError("ONNX Runtime is not enabled in gai build. Put package files under sdk/gai/third_party/onnxruntime and rebuild.");
    inst->initialized = true;
    inst->ortEnabled = false;
    inst->activeBackend = GAI_BACKEND_CPU;
    return GAI_STATUS_OK;
#endif
}

extern "C" GAI_API int gai_load_model(gai_handle h, const wchar_t* model_path)
{
    if (!h || !model_path || !model_path[0])
        return GAI_STATUS_INVALID_ARG;

    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);

    if (!inst->initialized)
    {
        inst->setError("AI module is not initialized.");
        return GAI_STATUS_NOT_READY;
    }

#if defined(GAI_ENABLE_ORT)
    try
    {
        if (!inst->env || !inst->sessionOptions)
        {
            inst->setError("ONNX Runtime environment is not ready.");
            return GAI_STATUS_NOT_READY;
        }

        inst->session = std::make_unique<Ort::Session>(
            *inst->env,
            model_path,
            *inst->sessionOptions);
        return GAI_STATUS_OK;
    }
    catch (const Ort::Exception &e)
    {
        inst->setError(std::string("Load model failed: ") + e.what());
        inst->session.reset();
        return GAI_STATUS_RUNTIME_ERROR;
    }
    catch (const std::exception &e)
    {
        inst->setError(std::string("Load model failed: ") + e.what());
        inst->session.reset();
        return GAI_STATUS_RUNTIME_ERROR;
    }
#else
    inst->setError(std::string("Load model skipped because ORT is disabled. path=") + narrow_from_wide(model_path));
    return GAI_STATUS_NOT_SUPPORTED;
#endif
}

extern "C" GAI_API int gai_get_active_backend(gai_handle h)
{
    if (!h)
        return GAI_STATUS_INVALID_ARG;
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    return inst->activeBackend;
}

extern "C" GAI_API int gai_is_ort_enabled(gai_handle h)
{
    if (!h)
        return 0;
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    return inst->ortEnabled ? 1 : 0;
}

extern "C" GAI_API const char* gai_get_last_error(gai_handle h)
{
    if (!h)
        return "Invalid gai handle";
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    return inst->lastError.empty() ? "" : inst->lastError.c_str();
}
