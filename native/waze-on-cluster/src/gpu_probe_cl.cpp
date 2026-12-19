// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Robert Nisipeanu
/* One-shot GPU capability probe. OpenCL is optional on the head unit, so
 * keep every type and entry point local and load the ICD dynamically. */
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

namespace {

using cl_int = int32_t;
using cl_uint = uint32_t;
using cl_ulong = uint64_t;
using cl_bool = cl_uint;
using cl_device_type = cl_ulong;
using cl_platform_id = struct _cl_platform_id *;
using cl_device_id = struct _cl_device_id *;

constexpr cl_int kSuccess = 0;
constexpr cl_int kDeviceNotFound = -1;
constexpr cl_device_type kDeviceTypeGpu = 1u << 2;
constexpr cl_uint kPlatformVersion = 0x0901;
constexpr cl_uint kPlatformName = 0x0902;
constexpr cl_uint kPlatformVendor = 0x0903;
constexpr cl_uint kDeviceMaxComputeUnits = 0x1002;
constexpr cl_uint kDeviceMaxWorkGroupSize = 0x1004;
constexpr cl_uint kDeviceMaxWorkItemDimensions = 0x1003;
constexpr cl_uint kDeviceMaxWorkItemSizes = 0x1005;
constexpr cl_uint kDeviceMaxClockFrequency = 0x100c;
constexpr cl_uint kDeviceAddressBits = 0x100d;
constexpr cl_uint kDeviceMaxMemAllocSize = 0x1010;
constexpr cl_uint kDeviceGlobalMemSize = 0x101f;
constexpr cl_uint kDeviceLocalMemSize = 0x1023;
constexpr cl_uint kDeviceName = 0x102b;
constexpr cl_uint kDeviceVendor = 0x102c;
constexpr cl_uint kDriverVersion = 0x102d;
constexpr cl_uint kDeviceVersion = 0x102f;
constexpr cl_uint kDeviceExtensions = 0x1030;
constexpr cl_uint kDeviceHostUnifiedMemory = 0x1035;
constexpr cl_uint kDeviceOpenclCVersion = 0x103d;

using GetPlatformIDs = cl_int (*)(cl_uint, cl_platform_id *, cl_uint *);
using GetPlatformInfo = cl_int (*)(cl_platform_id, cl_uint, size_t, void *, size_t *);
using GetDeviceIDs = cl_int (*)(cl_platform_id, cl_device_type, cl_uint, cl_device_id *, cl_uint *);
using GetDeviceInfo = cl_int (*)(cl_device_id, cl_uint, size_t, void *, size_t *);

std::string safe(const std::string &input, size_t limit)
{
    std::string out;
    out.reserve(std::min(input.size(), limit));
    for (char c : input) {
        if (out.size() == limit)
            break;
        const unsigned char u = (unsigned char)c;
        out += u >= 32 && u != 127 ? c : ' ';
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\0'))
        out.pop_back();
    return out;
}

template <typename Handle, typename Get>
std::string text_info(Handle handle, cl_uint key, Get get, size_t limit = 40)
{
    size_t bytes = 0;
    if (get(handle, key, 0, nullptr, &bytes) != kSuccess || !bytes || bytes > 65536)
        return "unavailable";
    std::vector<char> value(bytes);
    if (get(handle, key, value.size(), value.data(), nullptr) != kSuccess)
        return "unavailable";
    return safe(std::string(value.data(), strnlen(value.data(), value.size())), limit);
}

template <typename T>
T value_info(cl_device_id device, cl_uint key, GetDeviceInfo get)
{
    T value{};
    return get(device, key, sizeof value, &value, nullptr) == kSuccess ? value : T{};
}

bool extension(const std::string &extensions, const char *name)
{
    size_t at = 0;
    const size_t n = strlen(name);
    while ((at = extensions.find(name, at)) != std::string::npos) {
        const bool before = !at || extensions[at - 1] == ' ';
        const bool after = at + n == extensions.size() || extensions[at + n] == ' ';
        if (before && after)
            return true;
        at += n;
    }
    return false;
}

void probe_cm()
{
    const char *const names[] = {"igfxcmrt64.so", "libigfxcmrt64.so", "libigfxcmrt.so"};
    for (const char *name : names) {
        void *library = dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (library) {
            printf("cm: runtime available library %s\n", name);
            fflush(stdout);
            dlclose(library);
            return;
        }
    }
    printf("cm: runtime unavailable\n");
    fflush(stdout);
}

}  // namespace

void probe_cl()
{
    probe_cm();
    void *library = dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!library)
        library = dlopen("libOpenCL.so", RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        printf("opencl: loader unavailable\n");
        fflush(stdout);
        return;
    }
    const auto platforms_fn = reinterpret_cast<GetPlatformIDs>(dlsym(library, "clGetPlatformIDs"));
    const auto platform_info = reinterpret_cast<GetPlatformInfo>(dlsym(library, "clGetPlatformInfo"));
    const auto devices_fn = reinterpret_cast<GetDeviceIDs>(dlsym(library, "clGetDeviceIDs"));
    const auto device_info = reinterpret_cast<GetDeviceInfo>(dlsym(library, "clGetDeviceInfo"));
    if (!platforms_fn || !platform_info || !devices_fn || !device_info) {
        printf("opencl: loader missing required entry points\n");
        fflush(stdout);
        dlclose(library);
        return;
    }

    cl_uint count = 0;
    cl_int status = platforms_fn(0, nullptr, &count);
    if (status != kSuccess || !count) {
        printf("opencl: no platforms status %d\n", status);
        fflush(stdout);
        dlclose(library);
        return;
    }
    count = std::min(count, 4u);
    std::vector<cl_platform_id> platforms(count);
    status = platforms_fn(count, platforms.data(), nullptr);
    if (status != kSuccess) {
        printf("opencl: platform enumeration failed status %d\n", status);
        fflush(stdout);
        dlclose(library);
        return;
    }

    unsigned gpu_count = 0;
    for (cl_uint p = 0; p < count; ++p) {
        printf("opencl: platform %u name %s vendor %s version %s\n", p,
               text_info(platforms[p], kPlatformName, platform_info).c_str(),
               text_info(platforms[p], kPlatformVendor, platform_info).c_str(),
               text_info(platforms[p], kPlatformVersion, platform_info).c_str());
        fflush(stdout);
        cl_uint devices = 0;
        status = devices_fn(platforms[p], kDeviceTypeGpu, 0, nullptr, &devices);
        if (status == kDeviceNotFound || (status == kSuccess && !devices))
            continue;
        if (status != kSuccess) {
            printf("opencl: platform %u GPU enumeration failed status %d\n", p, status);
            fflush(stdout);
            continue;
        }
        devices = std::min(devices, 4u);
        std::vector<cl_device_id> ids(devices);
        status = devices_fn(platforms[p], kDeviceTypeGpu, devices, ids.data(), nullptr);
        if (status != kSuccess)
            continue;
        for (cl_uint d = 0; d < devices; ++d) {
            const auto id = ids[d];
            const auto extensions = text_info(id, kDeviceExtensions, device_info, 65535);
            const cl_uint dimensions = value_info<cl_uint>(id, kDeviceMaxWorkItemDimensions, device_info);
            std::vector<size_t> items(dimensions <= 64 ? dimensions : 0);
            if (!items.empty())
                device_info(id, kDeviceMaxWorkItemSizes, items.size() * sizeof(size_t), items.data(), nullptr);
            printf("opencl: GPU %u name %s vendor %s device %s driver %s C %s\n", gpu_count,
                   text_info(id, kDeviceName, device_info).c_str(), text_info(id, kDeviceVendor, device_info).c_str(),
                   text_info(id, kDeviceVersion, device_info).c_str(), text_info(id, kDriverVersion, device_info).c_str(),
                   text_info(id, kDeviceOpenclCVersion, device_info).c_str());
            printf("opencl: GPU %u units %u clock %uMHz address %ubit group %zu items %zu/%zu/%zu unified %u\n", gpu_count,
                   value_info<cl_uint>(id, kDeviceMaxComputeUnits, device_info),
                   value_info<cl_uint>(id, kDeviceMaxClockFrequency, device_info),
                   value_info<cl_uint>(id, kDeviceAddressBits, device_info),
                   value_info<size_t>(id, kDeviceMaxWorkGroupSize, device_info),
                   items.size() > 0 ? items[0] : 0, items.size() > 1 ? items[1] : 0, items.size() > 2 ? items[2] : 0,
                   value_info<cl_bool>(id, kDeviceHostUnifiedMemory, device_info));
            printf("opencl: GPU %u memory global %lluMiB alloc %lluMiB local %lluKiB sharing gl %u egl %u vaapi %u usm %u\n",
                   gpu_count, (unsigned long long)(value_info<cl_ulong>(id, kDeviceGlobalMemSize, device_info) >> 20),
                   (unsigned long long)(value_info<cl_ulong>(id, kDeviceMaxMemAllocSize, device_info) >> 20),
                   (unsigned long long)(value_info<cl_ulong>(id, kDeviceLocalMemSize, device_info) >> 10),
                   extension(extensions, "cl_khr_gl_sharing"), extension(extensions, "cl_khr_egl_image"),
                   extension(extensions, "cl_intel_va_api_media_sharing"),
                   extension(extensions, "cl_intel_unified_shared_memory"));
            fflush(stdout);
            ++gpu_count;
        }
    }
    printf("opencl: GPU devices %u\n", gpu_count);
    fflush(stdout);
    dlclose(library);
}
