// NVIDIA DLSS (issue #30), Windows with Direct3D 12 and an RTX GPU: NGX runs on the Direct3D 12
// device Dawn renders with (dawn::native::d3d12::GetD3D12Device). This program uses NVIDIA's DLSS
// SDK (NVIDIA RTX SDKs license; nvngx_dlss.dll ships next to the program, the SDK itself is fetched
// at build time and never committed). Step 1: NGX is started and asked whether DLSS can run here.
#include "dlss.h"

#include "runtime.h"

#include <aurora/gfx.hpp>
#include <aurora/aurora.h>

#ifdef R2_DLSS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <dawn/native/D3D12Backend.h>
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers_d3d.h>
#endif

#include <cstdlib>
#include <filesystem>
#include <string>

namespace rt::gfx::dlss {
namespace {
std::string s_status = "not started";
bool s_available = false;
#ifdef R2_DLSS
Microsoft::WRL::ComPtr<ID3D12Device> s_device;
NVSDK_NGX_Parameter* s_caps = nullptr;
bool s_ngxUp = false;

// A project ID of the port's own (NGX with a custom engine asks for one; any GUID)
constexpr const char* kProjectId = "6b1f3c2e-8d4a-4f7b-9e21-5c7a0d93b4e6";

const char* resultText(NVSDK_NGX_Result r) {
    switch (r) {
    case NVSDK_NGX_Result_Success: return "success";
    case NVSDK_NGX_Result_FAIL_FeatureNotSupported: return "feature not supported";
    case NVSDK_NGX_Result_FAIL_PlatformError: return "platform error";
    case NVSDK_NGX_Result_FAIL_FeatureAlreadyExists: return "feature already exists";
    case NVSDK_NGX_Result_FAIL_FeatureNotFound: return "feature not found";
    case NVSDK_NGX_Result_FAIL_InvalidParameter: return "invalid parameter";
    case NVSDK_NGX_Result_FAIL_ScratchBufferTooSmall: return "scratch buffer too small";
    case NVSDK_NGX_Result_FAIL_NotInitialized: return "not initialized";
    case NVSDK_NGX_Result_FAIL_UnsupportedInputFormat: return "unsupported input format";
    case NVSDK_NGX_Result_FAIL_RWFlagMissing: return "read/write flag missing";
    case NVSDK_NGX_Result_FAIL_MissingInput: return "missing input";
    case NVSDK_NGX_Result_FAIL_UnableToInitializeFeature: return "unable to initialize the feature";
    case NVSDK_NGX_Result_FAIL_OutOfDate: return "out of date (driver)";
    case NVSDK_NGX_Result_FAIL_OutOfGPUMemory: return "out of GPU memory";
    case NVSDK_NGX_Result_FAIL_UnsupportedFormat: return "unsupported format";
    case NVSDK_NGX_Result_FAIL_UnableToWriteToAppDataPath: return "unable to write to the app data path";
    case NVSDK_NGX_Result_FAIL_UnsupportedParameter: return "unsupported parameter";
    case NVSDK_NGX_Result_FAIL_Denied: return "denied";
    case NVSDK_NGX_Result_FAIL_NotImplemented: return "not implemented";
    default: return "failed";
    }
}
#endif
}  // namespace

void init() {
#ifdef R2_DLSS
    if (s_ngxUp) return;
    // (in development: NGX takes ~1.4 s to start, so only with R2_DLSS=1 until DLSS draws frames)
    if (const char* e = getenv("R2_DLSS"); !e || *e != '1') {
        s_status = "in development (R2_DLSS=1)";
        return;
    }
    if (aurora_get_backend() != BACKEND_D3D12) {
        s_status = "needs Direct3D 12";
        logf("dlss", "DLSS: not available (the renderer is not Direct3D 12)");
        return;
    }
    const wgpu::Device device = aurora::gfx::device();
    s_device = dawn::native::d3d12::GetD3D12Device(device.Get());
    if (!s_device) {
        s_status = "no Direct3D 12 device";
        logf("dlss", "DLSS: not available (no Direct3D 12 device from Dawn)");
        return;
    }
    // NGX's own logs and caches: the system's temporary folder (nothing of the player's)
    std::error_code ec;
    const std::filesystem::path data = std::filesystem::temp_directory_path(ec) / "TwinSnakesRecomp-ngx";
    std::filesystem::create_directories(data, ec);
    const NVSDK_NGX_Result r = NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0",
                                                                   data.wstring().c_str(), s_device.Get());
    if (NVSDK_NGX_FAILED(r)) {
        s_status = std::string("NGX did not start: ") + resultText(r);
        logf("dlss", "DLSS: NGX did not start (%s, 0x%08X)", resultText(r), unsigned(r));
        return;
    }
    s_ngxUp = true;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_D3D12_GetCapabilityParameters(&s_caps)) || !s_caps) {
        s_status = "no capability parameters";
        logf("dlss", "DLSS: NGX started, but gave no capability parameters");
        return;
    }
    int available = 0, needsDriver = 0;
    unsigned minMajor = 0, minMinor = 0;
    NVSDK_NGX_Result featureInit = NVSDK_NGX_Result_Fail;
    s_caps->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    s_caps->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsDriver);
    s_caps->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &minMajor);
    s_caps->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minMinor);
    s_caps->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, reinterpret_cast<int*>(&featureInit));
    s_available = available != 0;
    if (needsDriver)
        s_status = "needs NVIDIA driver " + std::to_string(minMajor) + "." + std::to_string(minMinor) + " or newer";
    else
        s_status = s_available ? "available" : std::string("not available here (") + resultText(featureInit) + ")";
    logf("dlss", "DLSS: %s (NGX started on Dawn's Direct3D 12 device)", s_status.c_str());
#endif
}

void shutdown() {
#ifdef R2_DLSS
    if (!s_ngxUp) return;
    if (s_caps) NVSDK_NGX_D3D12_DestroyParameters(s_caps);
    s_caps = nullptr;
    NVSDK_NGX_D3D12_Shutdown1(s_device.Get());
    s_ngxUp = false;
#endif
}

bool available() { return s_available; }
const std::string& status() { return s_status; }

}  // namespace rt::gfx::dlss
