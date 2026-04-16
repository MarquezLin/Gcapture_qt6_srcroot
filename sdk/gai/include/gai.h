#pragma once

#include <stdint.h>

#if defined(_WIN32)
  #if defined(GAI_BUILD)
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

typedef void *gai_handle;

typedef enum gai_backend_e
{
    GAI_BACKEND_CPU = 0,
    GAI_BACKEND_DIRECTML = 1,
} gai_backend_t;

typedef enum gai_status_e
{
    GAI_STATUS_OK = 0,
    GAI_STATUS_INVALID_ARGUMENT = -1,
    GAI_STATUS_NOT_INITIALIZED = -2,
    GAI_STATUS_INTERNAL_ERROR = -3,
} gai_status_t;

GAI_API uint32_t gai_get_version(void);
GAI_API const char *gai_get_version_string(void);
GAI_API gai_handle gai_create(void);
GAI_API void gai_destroy(gai_handle h);
GAI_API gai_status_t gai_initialize(gai_handle h, int backend);
GAI_API const char *gai_get_last_error(gai_handle h);

#ifdef __cplusplus
}
#endif
