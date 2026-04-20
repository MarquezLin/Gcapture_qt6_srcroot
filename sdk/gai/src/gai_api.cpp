#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "gai.h"

#include <windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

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
        oss << "gai 1.2.0 | ORT=";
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

    static const char *tensorElementTypeToString(ONNXTensorElementDataType t)
    {
        switch (t)
        {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: return "float";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: return "uint8";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8: return "int8";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: return "uint16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16: return "int16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: return "int32";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: return "int64";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: return "bool";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: return "double";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: return "uint32";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: return "uint64";
        default: return "unknown";
        }
    }

    static std::string shapeToString(const std::vector<int64_t> &shape)
    {
        std::ostringstream oss;
        oss << "[";
        for (size_t i = 0; i < shape.size(); ++i)
        {
            if (i)
                oss << ", ";
            oss << shape[i];
        }
        oss << "]";
        return oss.str();
    }

    static std::string appendTensorInfoLine(const char *kind, size_t index, const std::string &name, const Ort::TypeInfo &typeInfo)
    {
        std::ostringstream oss;
        oss << kind << "[" << index << "] name=" << name;
        try
        {
            auto tensorInfo = typeInfo.GetTensorTypeAndShapeInfo();
            oss << " type=" << tensorElementTypeToString(tensorInfo.GetElementType())
                << " shape=" << shapeToString(tensorInfo.GetShape());
        }
        catch (...)
        {
            oss << " type=<non-tensor-or-unavailable>";
        }
        return oss.str();
    }

    struct FaceResult
    {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        float score = 0.0f;
    };

    struct GaiInstance
    {
        std::mutex mutex;
        int requestedBackend = GAI_BACKEND_CPU;
        int activeBackend = GAI_BACKEND_CPU;
        bool initialized = false;
        bool ortEnabled = false;
        std::string lastError;
        std::string modelIoReport;
        std::string lastRunReport;
        std::wstring loadedModelPath;
        std::vector<FaceResult> lastFaces;

#if defined(GAI_ENABLE_ORT)
        std::unique_ptr<Ort::Env> env;
        std::unique_ptr<Ort::SessionOptions> sessionOptions;
        std::unique_ptr<Ort::Session> session;
        std::vector<std::string> inputNames;
        std::vector<std::string> outputNames;
        std::vector<const char *> inputNamePtrs;
        std::vector<const char *> outputNamePtrs;
        int64_t inputTensorN = 1;
        int64_t inputTensorC = 3;
        int64_t inputTensorH = 320;
        int64_t inputTensorW = 320;
#endif

        void setError(const std::string &msg)
        {
            lastError = msg;
        }
    };

    static constexpr const char *kVersionString = "gai 1.2.0";
    static const std::string kBuildInfoString = buildInfoString();

#if defined(GAI_ENABLE_ORT)
    static bool prepareSessionMetadata(GaiInstance &inst, std::string &err)
    {
        if (!inst.session)
        {
            err = "Session is null.";
            return false;
        }

        Ort::AllocatorWithDefaultOptions allocator;
        inst.inputNames.clear();
        inst.outputNames.clear();
        inst.inputNamePtrs.clear();
        inst.outputNamePtrs.clear();

        const size_t inputCount = inst.session->GetInputCount();
        const size_t outputCount = inst.session->GetOutputCount();
        if (inputCount == 0 || outputCount == 0)
        {
            err = "Model has no inputs or outputs.";
            return false;
        }

        for (size_t i = 0; i < inputCount; ++i)
        {
            auto name = inst.session->GetInputNameAllocated(i, allocator);
            inst.inputNames.emplace_back(name ? name.get() : "");
        }
        for (size_t i = 0; i < outputCount; ++i)
        {
            auto name = inst.session->GetOutputNameAllocated(i, allocator);
            inst.outputNames.emplace_back(name ? name.get() : "");
        }
        for (const auto &s : inst.inputNames)
            inst.inputNamePtrs.push_back(s.c_str());
        for (const auto &s : inst.outputNames)
            inst.outputNamePtrs.push_back(s.c_str());

        std::ostringstream report;
        report << "Model IO metadata" << "\n";
        report << "input_count=" << inputCount << " output_count=" << outputCount;
        for (size_t i = 0; i < inputCount; ++i)
        {
            report << "\n" << appendTensorInfoLine("input", i, inst.inputNames[i], inst.session->GetInputTypeInfo(i));
        }
        for (size_t i = 0; i < outputCount; ++i)
        {
            report << "\n" << appendTensorInfoLine("output", i, inst.outputNames[i], inst.session->GetOutputTypeInfo(i));
        }
        inst.modelIoReport = report.str();

        auto inputTypeInfo = inst.session->GetInputTypeInfo(0);
        auto inputTensorInfo = inputTypeInfo.GetTensorTypeAndShapeInfo();
        auto inputShape = inputTensorInfo.GetShape();
        if (inputShape.size() != 4)
        {
            err = "Only 4D input tensor is supported in gai v1.";
            return false;
        }

        inst.inputTensorN = inputShape[0] > 0 ? inputShape[0] : 1;
        inst.inputTensorC = inputShape[1] > 0 ? inputShape[1] : 3;
        inst.inputTensorH = inputShape[2] > 0 ? inputShape[2] : 320;
        inst.inputTensorW = inputShape[3] > 0 ? inputShape[3] : 320;

        if (inst.inputTensorC != 3)
        {
            err = "Only 3-channel RGB models are supported in gai v1.";
            return false;
        }

        return true;
    }

    static void resizeBgraToRgbPlanarFloat(const unsigned char *src,
                                           int srcW,
                                           int srcH,
                                           int srcStride,
                                           int dstW,
                                           int dstH,
                                           std::vector<float> &dst)
    {
        dst.assign(static_cast<size_t>(3) * static_cast<size_t>(dstW) * static_cast<size_t>(dstH), 0.0f);
        const size_t planeSize = static_cast<size_t>(dstW) * static_cast<size_t>(dstH);
        float *dstR = dst.data();
        float *dstG = dst.data() + planeSize;
        float *dstB = dst.data() + planeSize * 2;

        for (int y = 0; y < dstH; ++y)
        {
            const int sy = std::min(srcH - 1, (y * srcH) / dstH);
            const unsigned char *srcRow = src + sy * srcStride;
            for (int x = 0; x < dstW; ++x)
            {
                const int sx = std::min(srcW - 1, (x * srcW) / dstW);
                const unsigned char *p = srcRow + sx * 4;
                const unsigned char b = p[0];
                const unsigned char g = p[1];
                const unsigned char r = p[2];
                const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(dstW) + static_cast<size_t>(x);
                dstR[idx] = static_cast<float>(r) / 255.0f;
                dstG[idx] = static_cast<float>(g) / 255.0f;
                dstB[idx] = static_cast<float>(b) / 255.0f;
            }
        }
    }

    static bool parseYunetOutput(const Ort::Value &output,
                                 int srcW,
                                 int srcH,
                                 int modelW,
                                 int modelH,
                                 std::vector<FaceResult> &faces,
                                 std::string &err)
    {
        faces.clear();
        if (!output.IsTensor())
        {
            err = "Output is not a tensor.";
            return false;
        }

        auto info = output.GetTensorTypeAndShapeInfo();
        auto shape = info.GetShape();
        const size_t elemCount = info.GetElementCount();
        if (elemCount == 0)
            return true;

        const float *data = output.GetTensorData<float>();
        if (!data)
        {
            err = "Output tensor data is null.";
            return false;
        }

        size_t rows = 0;
        size_t cols = 0;
        if (shape.size() == 3)
        {
            rows = static_cast<size_t>(shape[1] > 0 ? shape[1] : 0);
            cols = static_cast<size_t>(shape[2] > 0 ? shape[2] : 0);
        }
        else if (shape.size() == 2)
        {
            rows = static_cast<size_t>(shape[0] > 0 ? shape[0] : 0);
            cols = static_cast<size_t>(shape[1] > 0 ? shape[1] : 0);
        }
        else
        {
            err = "Unsupported output tensor rank for face parsing.";
            return false;
        }

        if (cols < 15 || rows == 0)
        {
            err = "Output tensor shape is not compatible with YuNet-style [N,15] detections.";
            return false;
        }

        const float scaleX = static_cast<float>(srcW) / static_cast<float>(modelW);
        const float scaleY = static_cast<float>(srcH) / static_cast<float>(modelH);
        const float scoreThreshold = 0.6f;

        for (size_t i = 0; i < rows; ++i)
        {
            const float *row = data + i * cols;
            const float score = row[14];
            if (score < scoreThreshold)
                continue;

            FaceResult face;
            face.x = row[0] * scaleX;
            face.y = row[1] * scaleY;
            face.w = row[2] * scaleX;
            face.h = row[3] * scaleY;
            face.score = score;

            if (face.w <= 1.0f || face.h <= 1.0f)
                continue;

            face.x = std::max(0.0f, face.x);
            face.y = std::max(0.0f, face.y);
            if (face.x + face.w > srcW)
                face.w = std::max(0.0f, static_cast<float>(srcW) - face.x);
            if (face.y + face.h > srcH)
                face.h = std::max(0.0f, static_cast<float>(srcH) - face.y);
            if (face.w <= 1.0f || face.h <= 1.0f)
                continue;

            faces.push_back(face);
        }

        std::sort(faces.begin(), faces.end(), [](const FaceResult &a, const FaceResult &b)
                  { return a.score > b.score; });
        return true;
    }
#endif
}

extern "C" GAI_API const char *gai_get_version_string(void)
{
    return kVersionString;
}

extern "C" GAI_API const char *gai_get_build_info_string(void)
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
    inst->modelIoReport.clear();
    inst->lastRunReport.clear();
    inst->lastFaces.clear();
    inst->loadedModelPath.clear();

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

extern "C" GAI_API int gai_load_model(gai_handle h, const wchar_t *model_path)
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

        inst->session = std::make_unique<Ort::Session>(*inst->env, model_path, *inst->sessionOptions);
        std::string metaErr;
        if (!prepareSessionMetadata(*inst, metaErr))
        {
            inst->setError(std::string("Model metadata parse failed: ") + metaErr);
            inst->session.reset();
            return GAI_STATUS_RUNTIME_ERROR;
        }

        inst->loadedModelPath = model_path;
        inst->lastFaces.clear();
        inst->lastRunReport.clear();
        inst->lastError.clear();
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

extern "C" GAI_API int gai_run_bgra_test(gai_handle h, const unsigned char *data, int width, int height, int stride)
{
    if (!h || !data || width <= 0 || height <= 0 || stride < width * 4)
        return GAI_STATUS_INVALID_ARG;

    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    inst->lastFaces.clear();

    if (!inst->initialized)
    {
        inst->setError("AI module is not initialized.");
        return GAI_STATUS_NOT_READY;
    }

#if defined(GAI_ENABLE_ORT)
    if (!inst->session)
    {
        inst->setError("Model is not loaded.");
        return GAI_STATUS_NOT_READY;
    }

    try
    {
        const int modelW = static_cast<int>(inst->inputTensorW);
        const int modelH = static_cast<int>(inst->inputTensorH);
        std::vector<float> inputTensorValues;
        resizeBgraToRgbPlanarFloat(data, width, height, stride, modelW, modelH, inputTensorValues);

        std::array<int64_t, 4> inputShape = {
            inst->inputTensorN,
            inst->inputTensorC,
            inst->inputTensorH,
            inst->inputTensorW};
        Ort::MemoryInfo memoryInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::Value inputTensor = Ort::Value::CreateTensor<float>(
            memoryInfo,
            inputTensorValues.data(),
            inputTensorValues.size(),
            inputShape.data(),
            inputShape.size());

        auto outputValues = inst->session->Run(
            Ort::RunOptions{nullptr},
            inst->inputNamePtrs.data(),
            &inputTensor,
            1,
            inst->outputNamePtrs.data(),
            inst->outputNamePtrs.size());

        if (outputValues.empty())
        {
            inst->lastRunReport = "Run outputs\n<none>";
            inst->setError("Session run returned no outputs.");
            return GAI_STATUS_RUNTIME_ERROR;
        }

        std::ostringstream runReport;
        runReport << "Run outputs";
        for (size_t i = 0; i < outputValues.size(); ++i)
        {
            const std::string name = (i < inst->outputNames.size()) ? inst->outputNames[i] : std::string();
            if (!outputValues[i].IsTensor())
            {
                runReport << "\noutput[" << i << "] name=" << name << " type=<non-tensor>";
                continue;
            }
            auto info = outputValues[i].GetTensorTypeAndShapeInfo();
            runReport << "\noutput[" << i << "] name=" << name
                      << " type=" << tensorElementTypeToString(info.GetElementType())
                      << " shape=" << shapeToString(info.GetShape())
                      << " elements=" << info.GetElementCount();
        }
        inst->lastRunReport = runReport.str();

        std::string parseErr;
        if (!parseYunetOutput(outputValues[0], width, height, modelW, modelH, inst->lastFaces, parseErr))
        {
            inst->setError(std::string("Parse output failed: ") + parseErr);
            return GAI_STATUS_RUNTIME_ERROR;
        }

        inst->lastError.clear();
        return GAI_STATUS_OK;
    }
    catch (const Ort::Exception &e)
    {
        inst->setError(std::string("Run inference failed: ") + e.what());
        return GAI_STATUS_RUNTIME_ERROR;
    }
    catch (const std::exception &e)
    {
        inst->setError(std::string("Run inference failed: ") + e.what());
        return GAI_STATUS_RUNTIME_ERROR;
    }
#else
    inst->setError("Run inference skipped because ORT is disabled.");
    return GAI_STATUS_NOT_SUPPORTED;
#endif
}

extern "C" GAI_API int gai_get_last_face_count(gai_handle h)
{
    if (!h)
        return GAI_STATUS_INVALID_ARG;
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    return static_cast<int>(inst->lastFaces.size());
}

extern "C" GAI_API int gai_get_last_face(gai_handle h, int index, gai_face_t *out_face)
{
    if (!h || !out_face || index < 0)
        return GAI_STATUS_INVALID_ARG;
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    if (index >= static_cast<int>(inst->lastFaces.size()))
        return GAI_STATUS_INVALID_ARG;
    const FaceResult &face = inst->lastFaces[static_cast<size_t>(index)];
    out_face->x = face.x;
    out_face->y = face.y;
    out_face->w = face.w;
    out_face->h = face.h;
    out_face->score = face.score;
    return GAI_STATUS_OK;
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

extern "C" GAI_API const char *gai_get_last_error(gai_handle h)
{
    if (!h)
        return "Invalid gai handle";
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    return inst->lastError.empty() ? "" : inst->lastError.c_str();
}

extern "C" GAI_API const char *gai_get_model_io_report(gai_handle h)
{
    if (!h)
        return "Invalid gai handle";
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    return inst->modelIoReport.empty() ? "" : inst->modelIoReport.c_str();
}

extern "C" GAI_API const char *gai_get_last_run_report(gai_handle h)
{
    if (!h)
        return "Invalid gai handle";
    auto *inst = static_cast<GaiInstance *>(h);
    std::lock_guard<std::mutex> lock(inst->mutex);
    return inst->lastRunReport.empty() ? "" : inst->lastRunReport.c_str();
}
