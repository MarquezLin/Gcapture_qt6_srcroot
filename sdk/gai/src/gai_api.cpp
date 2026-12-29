#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "gai.h"

#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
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

    // YuNet takes BGR planes with values 0..255 (OpenCV blobFromImage with no
    // scaling). The image is scaled to fit the model input with its aspect
    // ratio kept, placed at the top-left and padded with black, so a model
    // coordinate maps back to the source by dividing by `scale`.
    static void letterboxBgraToBgrPlanarFloat(const unsigned char *src,
                                              int srcW,
                                              int srcH,
                                              int srcStride,
                                              int dstW,
                                              int dstH,
                                              float scale,
                                              std::vector<float> &dst)
    {
        const size_t planeSize = static_cast<size_t>(dstW) * static_cast<size_t>(dstH);
        dst.assign(planeSize * 3, 0.0f);
        float *dstB = dst.data();
        float *dstG = dst.data() + planeSize;
        float *dstR = dst.data() + planeSize * 2;

        const int fitW = std::min(dstW, std::max(1, static_cast<int>(std::lround(srcW * scale))));
        const int fitH = std::min(dstH, std::max(1, static_cast<int>(std::lround(srcH * scale))));

        for (int y = 0; y < fitH; ++y)
        {
            const float fy = std::clamp((y + 0.5f) / scale - 0.5f, 0.0f, static_cast<float>(srcH - 1));
            const int y0 = static_cast<int>(fy);
            const int y1 = std::min(y0 + 1, srcH - 1);
            const float wy = fy - static_cast<float>(y0);
            const unsigned char *row0 = src + static_cast<size_t>(y0) * srcStride;
            const unsigned char *row1 = src + static_cast<size_t>(y1) * srcStride;

            for (int x = 0; x < fitW; ++x)
            {
                const float fx = std::clamp((x + 0.5f) / scale - 0.5f, 0.0f, static_cast<float>(srcW - 1));
                const int x0 = static_cast<int>(fx);
                const int x1 = std::min(x0 + 1, srcW - 1);
                const float wx = fx - static_cast<float>(x0);

                const unsigned char *p00 = row0 + x0 * 4;
                const unsigned char *p01 = row0 + x1 * 4;
                const unsigned char *p10 = row1 + x0 * 4;
                const unsigned char *p11 = row1 + x1 * 4;
                auto sample = [&](int ch)
                {
                    const float top = p00[ch] + (p01[ch] - p00[ch]) * wx;
                    const float bottom = p10[ch] + (p11[ch] - p10[ch]) * wx;
                    return top + (bottom - top) * wy;
                };

                const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(dstW) + static_cast<size_t>(x);
                dstB[idx] = sample(0);
                dstG[idx] = sample(1);
                dstR[idx] = sample(2);
            }
        }
    }

    static float intersectionOverUnion(const FaceResult &a, const FaceResult &b)
    {
        const float x1 = std::max(a.x, b.x);
        const float y1 = std::max(a.y, b.y);
        const float x2 = std::min(a.x + a.w, b.x + b.w);
        const float y2 = std::min(a.y + a.h, b.y + b.h);
        const float inter = std::max(0.0f, x2 - x1) * std::max(0.0f, y2 - y1);
        const float uni = a.w * a.h + b.w * b.h - inter;
        return uni > 0.0f ? inter / uni : 0.0f;
    }

    // Decodes the raw YuNet (2023mar) heads the same way OpenCV's
    // FaceDetectorYN does. For each stride s in {8, 16, 32} the model emits
    // cls_s [1,N,1], obj_s [1,N,1], bbox_s [1,N,4] and kps_s [1,N,10], where
    // N = (W/s) * (H/s) and anchor i sits at grid cell (i % cols, i / cols).
    static bool decodeYunetOutputs(const std::vector<Ort::Value> &outputs,
                                   const std::vector<std::string> &outputNames,
                                   int modelW,
                                   int modelH,
                                   float scale,
                                   int srcW,
                                   int srcH,
                                   std::vector<FaceResult> &faces,
                                   std::string &err)
    {
        static constexpr int kStrides[] = {8, 16, 32};
        static constexpr float kScoreThreshold = 0.6f;
        static constexpr float kNmsThreshold = 0.3f;

        faces.clear();
        if (modelW % 32 != 0 || modelH % 32 != 0)
        {
            err = "YuNet input size must be a multiple of 32, got " + std::to_string(modelW) + "x" + std::to_string(modelH) + ".";
            return false;
        }

        auto headData = [&](const char *head, int stride, size_t anchors, size_t width, const float *&data)
        {
            const std::string name = std::string(head) + "_" + std::to_string(stride);
            for (size_t i = 0; i < outputs.size() && i < outputNames.size(); ++i)
            {
                if (outputNames[i] != name)
                    continue;
                if (!outputs[i].IsTensor())
                {
                    err = "Output " + name + " is not a tensor.";
                    return false;
                }
                auto info = outputs[i].GetTensorTypeAndShapeInfo();
                if (info.GetElementType() != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT)
                {
                    err = "Output " + name + " is not float.";
                    return false;
                }
                if (info.GetElementCount() != anchors * width)
                {
                    err = "Output " + name + " has " + std::to_string(info.GetElementCount()) + " elements, expected " +
                          std::to_string(anchors * width) + ".";
                    return false;
                }
                data = outputs[i].GetTensorData<float>();
                return true;
            }
            err = "Model has no output named " + name + "; not a YuNet model.";
            return false;
        };

        std::vector<FaceResult> candidates;
        for (int stride : kStrides)
        {
            const int cols = modelW / stride;
            const int rows = modelH / stride;
            const size_t anchors = static_cast<size_t>(cols) * static_cast<size_t>(rows);

            const float *cls = nullptr;
            const float *obj = nullptr;
            const float *bbox = nullptr;
            if (!headData("cls", stride, anchors, 1, cls) ||
                !headData("obj", stride, anchors, 1, obj) ||
                !headData("bbox", stride, anchors, 4, bbox))
                return false;

            for (int r = 0; r < rows; ++r)
            {
                for (int c = 0; c < cols; ++c)
                {
                    const size_t idx = static_cast<size_t>(r) * static_cast<size_t>(cols) + static_cast<size_t>(c);
                    const float clsScore = std::clamp(cls[idx], 0.0f, 1.0f);
                    const float objScore = std::clamp(obj[idx], 0.0f, 1.0f);
                    const float score = std::sqrt(clsScore * objScore);
                    if (score < kScoreThreshold)
                        continue;

                    const float *b = bbox + idx * 4;
                    const float cx = (static_cast<float>(c) + b[0]) * stride;
                    const float cy = (static_cast<float>(r) + b[1]) * stride;
                    const float w = std::exp(b[2]) * stride;
                    const float h = std::exp(b[3]) * stride;

                    // Model space -> source image space, clipped to the image.
                    const float x1 = std::clamp((cx - w * 0.5f) / scale, 0.0f, static_cast<float>(srcW));
                    const float y1 = std::clamp((cy - h * 0.5f) / scale, 0.0f, static_cast<float>(srcH));
                    const float x2 = std::clamp((cx + w * 0.5f) / scale, 0.0f, static_cast<float>(srcW));
                    const float y2 = std::clamp((cy + h * 0.5f) / scale, 0.0f, static_cast<float>(srcH));
                    if (x2 - x1 <= 1.0f || y2 - y1 <= 1.0f)
                        continue;

                    FaceResult face;
                    face.x = x1;
                    face.y = y1;
                    face.w = x2 - x1;
                    face.h = y2 - y1;
                    face.score = score;
                    candidates.push_back(face);
                }
            }
        }

        std::sort(candidates.begin(), candidates.end(), [](const FaceResult &a, const FaceResult &b)
                  { return a.score > b.score; });

        for (const FaceResult &cand : candidates)
        {
            bool suppressed = false;
            for (const FaceResult &kept : faces)
            {
                if (intersectionOverUnion(cand, kept) > kNmsThreshold)
                {
                    suppressed = true;
                    break;
                }
            }
            if (!suppressed)
                faces.push_back(cand);
        }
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
        const float scale = std::min(static_cast<float>(modelW) / static_cast<float>(width),
                                     static_cast<float>(modelH) / static_cast<float>(height));
        std::vector<float> inputTensorValues;
        letterboxBgraToBgrPlanarFloat(data, width, height, stride, modelW, modelH, scale, inputTensorValues);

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
        if (!decodeYunetOutputs(outputValues, inst->outputNames, modelW, modelH, scale, width, height, inst->lastFaces, parseErr))
        {
            inst->setError(std::string("Decode output failed: ") + parseErr);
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
