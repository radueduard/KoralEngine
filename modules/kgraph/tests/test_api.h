// What the application of a test runs on: Vulkan, or DirectX 12 with KORAL_TEST_API=dx12; and with KORAL_TEST_GPU the GPU of
// that number, or with that in its name. As in Koral's own tests.

#pragma once

#include <cstdlib>
#include <string_view>

#include <app/app.h>

inline kor::AppSettings TestSettings()
{
    const char* api = std::getenv("KORAL_TEST_API");
    const char* gpu = std::getenv("KORAL_TEST_GPU");
    return { .api = api && std::string_view(api) == "dx12" ? kor::API::eDirectX12 : kor::API::eVulkan, .platform = kor::WindowPlatform::eNone, .gpu = gpu ? gpu : "" };
}
