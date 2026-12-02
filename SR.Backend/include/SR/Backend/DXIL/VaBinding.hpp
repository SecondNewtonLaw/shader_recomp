#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "SR/Common/Diagnostic.hpp"

namespace SR::Backend::DXIL {

// The bindings a console module's raw GPU virtual addresses are lowered against.
// The table is one typed R32G32B32A32_UINT buffer (element 0 = {count, version,
// reserved, reserved}; element 1 + i = {baseVaLo, baseVaHi, sizeBytes, uavSlot}); the
// UAV range is `uavCount` typed R32_UINT buffers addressed by the slot the table
// names. Both live in space 15 and are reached with createHandleFromBinding.
struct VaBindingContract
{
    std::uint32_t tableSpace = 15;
    std::uint32_t uavSpace = 15;
    std::uint32_t tableCapacity = 4096; // entries after the header
    std::uint32_t uavCount = 4096;
};

struct VaBindingResult
{
    std::vector<std::uint8_t> bitcode;
    // The pipeline validation record rewritten for the two added resources.
    std::vector<std::uint8_t> psv0;
    // The feature bits the lowering adds to the module's entry point; the container's
    // Feature Info part has to state the same set.
    std::uint64_t featureFlags = 0;
    // The module now declares shader model 6.6, so the container must say so too.
    bool bumpedShaderModel = false;
    bool changed = false;
};

// Lower every xbox.global_load_* and xbox.global_store_* call to a lookup in the
// range table followed by an access through the UAV it names. The module gains the
// two bindings and moves to shader model 6.6, so the caller must replace its PSV0
// and the program header's version. A module without console memory intrinsics is
// returned unchanged.
[[nodiscard]] Result<VaBindingResult> BindVaAddresses(std::span<const std::uint8_t> bitcode,
                                                      std::span<const std::uint8_t> psv0,
                                                      const VaBindingContract& contract);

} // namespace SR::Backend::DXIL
