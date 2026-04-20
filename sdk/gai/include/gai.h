#pragma once

#ifdef _WIN32
  #ifdef GAI_BUILD_DLL
    #define GAI_API __declspec(dllexport)
  #else
    #define GAI_API __declspec(dllimport)
  #endif
#else
  #define GAI_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef void* gai_handle;

enum
{
    GAI_BACKEND_CPU = 0,
    GAI_BACKEND_DIRECTML = 1,
};

enum
{
    GAI_STATUS_OK = 0,
    GAI_STATUS_INVALID_ARG = -1,
    GAI_STATUS_NOT_READY = -2,
    GAI_STATUS_NOT_SUPPORTED = -3,
    GAI_STATUS_RUNTIME_ERROR = -4,
};

typedef struct gai_face_t
{
    float x;
    float y;
    float w;
    float h;
    float score;
} gai_face_t;

GAI_API const char* gai_get_version_string(void);
GAI_API const char* gai_get_build_info_string(void);

GAI_API gai_handle gai_create(void);
GAI_API void gai_destroy(gai_handle h);

GAI_API int gai_initialize(gai_handle h, int backend);
GAI_API int gai_load_model(gai_handle h, const wchar_t* model_path);
GAI_API int gai_run_bgra_test(gai_handle h, const unsigned char* data, int width, int height, int stride);
GAI_API int gai_get_last_face_count(gai_handle h);
GAI_API int gai_get_last_face(gai_handle h, int index, gai_face_t* out_face);
GAI_API int gai_get_active_backend(gai_handle h);
GAI_API int gai_is_ort_enabled(gai_handle h);
GAI_API const char* gai_get_last_error(gai_handle h);
GAI_API const char* gai_get_model_io_report(gai_handle h);
GAI_API const char* gai_get_last_run_report(gai_handle h);

#ifdef __cplusplus
}
#endif
