#pragma once
#include <windows.h>
#include <psapi.h>
#include <array>
#include <algorithm>
#include <cstdint>
#include <ostream>
#include <vector>

namespace memory_profile {
inline std::ostream* output{};
constexpr double mib = 1048576.0;

inline void stage(const char* name) {
    if (!output) return;
    PROCESS_MEMORY_COUNTERS_EX m{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(),
            reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m), sizeof(m))) {
        *output << "stage " << name << " working_mib=" << m.WorkingSetSize / mib
                << " private_commit_mib=" << m.PrivateUsage / mib << '\n';
    }
}

// Query page residency without touching or faulting the target pages.
inline void residentPages() {
    if (!output) return;
    SYSTEM_INFO system{};
    GetSystemInfo(&system);
    struct Totals { uint64_t committed{}, resident{}, exclusive{}; };
    std::array<Totals,3> totals{};
    std::array<PSAPI_WORKING_SET_EX_INFORMATION,512> pages{};
    size_t failedBatches{};
    uintptr_t address{};
    MEMORY_BASIC_INFORMATION region{};
    while (VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region)) == sizeof(region)) {
        const auto base = reinterpret_cast<uintptr_t>(region.BaseAddress);
        const auto end = base + region.RegionSize;
        if (end <= address) break;
        address = end;
        if (region.State != MEM_COMMIT) continue;
        auto& total = totals[region.Type == MEM_IMAGE ? 0 : region.Type == MEM_MAPPED ? 1 : 2];
        total.committed += region.RegionSize;
        for (auto page = base; page < end;) {
            size_t count = 0;
            while (page < end && count < pages.size()) {
                pages[count++].VirtualAddress = reinterpret_cast<void*>(page);
                page += system.dwPageSize;
            }
            if (!K32QueryWorkingSetEx(GetCurrentProcess(), pages.data(), static_cast<DWORD>(count * sizeof(pages[0])))) {
                ++failedBatches;
                continue;
            }
            for (size_t i = 0; i < count; ++i) {
                const auto& a = pages[i].VirtualAttributes;
                if (a.Valid) {
                    total.resident += system.dwPageSize;
                    if (!a.Shared) total.exclusive += system.dwPageSize;
                }
            }
        }
    }
    constexpr const char* names[] = {"image", "mapped", "private"};
    for (size_t i = 0; i < totals.size(); ++i)
        *output << "pages " << names[i] << " committed_address_mib=" << totals[i].committed / mib
                << " resident_mib=" << totals[i].resident / mib
                << " nonshareable_resident_mib=" << totals[i].exclusive / mib << '\n';
    *output << "page_query_failures=" << failedBatches << '\n';
}
}
