#pragma once

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "SR/Common/Diagnostic.hpp"

namespace SR::Backend::DXIL {

struct TranscodeOptions
{
    // The triple the module should declare.
    std::string_view triple = "dxil-ms-dx";
    // Named metadata a console module carries and DXIL does not define; the
    // validator rejects the module while any of it is present.
    bool dropXboxMetadata = true;
};

// Copy an LLVM bitcode module, replacing its target triple and dropping the named
// metadata DXIL does not define. Every other record - types, constants, functions,
// instructions and dx.* metadata - is copied unchanged, so a module that uses
// constructs DXIL does not allow keeps them, and the validator still names them.
[[nodiscard]] Result<std::vector<std::uint8_t>> TranscodeModule(std::span<const std::uint8_t> bitcode,
                                                              const TranscodeOptions& options);

} // namespace SR::Backend::DXIL
