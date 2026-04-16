#include "gai.h"

#include <new>
#include <string>

namespace
{
struct GaiContext
{
    bool initialized = false;
    int backend = GAI_BACKEND_CPU;
    std::string lastError;
};

static void setError(GaiContext *ctx, const char *msg)
{
    if (ctx)
        ctx->lastError = msg ? msg : "Unknown error";
}
} // namespace

extern "C"
{
uint32_t gai_get_version(void)
{
    return 0x00010000u; // 1.0.0
}

const char *gai_get_version_string(void)
{
    return "gai 1.0.0";
}

gai_handle gai_create(void)
{
    try
    {
        return new GaiContext();
    }
    catch (...)
    {
        return nullptr;
    }
}

void gai_destroy(gai_handle h)
{
    delete static_cast<GaiContext *>(h);
}

gai_status_t gai_initialize(gai_handle h, int backend)
{
    auto *ctx = static_cast<GaiContext *>(h);
    if (!ctx)
        return GAI_STATUS_INVALID_ARGUMENT;

    if (backend != GAI_BACKEND_CPU && backend != GAI_BACKEND_DIRECTML)
    {
        setError(ctx, "Unsupported backend.");
        return GAI_STATUS_INVALID_ARGUMENT;
    }

    ctx->backend = backend;
    ctx->initialized = true;
    ctx->lastError.clear();
    return GAI_STATUS_OK;
}

const char *gai_get_last_error(gai_handle h)
{
    auto *ctx = static_cast<GaiContext *>(h);
    if (!ctx)
        return "Invalid gai handle.";
    return ctx->lastError.empty() ? "" : ctx->lastError.c_str();
}
}
