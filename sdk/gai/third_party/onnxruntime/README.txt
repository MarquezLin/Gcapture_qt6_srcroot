Place the ONNX Runtime Windows native package here.

Expected layout:
  sdk/gai/third_party/onnxruntime/
    include/
      onnxruntime_cxx_api.h
      ...
    lib/
      onnxruntime.lib
    bin/
      onnxruntime.dll
      onnxruntime_providers_shared.dll   (if provided)
      DirectML.dll                       (if provided)

After placing the package files, rebuild the solution.
The gai.dll build will automatically enable ONNX Runtime support when it detects:
  include/onnxruntime_cxx_api.h
  lib/onnxruntime.lib
