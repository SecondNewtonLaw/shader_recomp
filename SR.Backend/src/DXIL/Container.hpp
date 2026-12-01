#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "SR/Backend/DXIL/IR.hpp"

namespace SR::Backend::DXIL {

// Wrap a program in the DXBC container D3D12 takes as D3D12_SHADER_BYTECODE: a
// DxilContainerHeader, then one DXIL part holding a DxilProgramHeader and the
// bitcode. The part table is a single entry because the reflection parts (PSV0,
// SFI0, the signature parts and STAT) are not written yet.
[[nodiscard]] std::vector<std::uint8_t> AssembleContainer(const Program& program);

// A container from a list of parts: a header, the offset table, the parts back to
// back, and the digest over the result. The retarget path builds its container this
// way because its program is bitcode that did not come from this backend's IR.
[[nodiscard]] std::vector<std::uint8_t> AssembleParts(
    const std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& parts);

void Append32(std::vector<std::uint8_t>& bytes, std::uint32_t value);

} // namespace SR::Backend::DXIL
