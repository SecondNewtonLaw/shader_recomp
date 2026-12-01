#pragma once

#include <cstdint>
#include <vector>

#include "SR/Backend/DXIL/IR.hpp"

namespace SR::Backend::DXIL {

// Wrap a program in the DXBC container D3D12 takes as D3D12_SHADER_BYTECODE: a
// DxilContainerHeader, then one DXIL part holding a DxilProgramHeader and the
// bitcode. The part table is a single entry because the reflection parts (PSV0,
// SFI0, the signature parts and STAT) are not written yet.
[[nodiscard]] std::vector<std::uint8_t> AssembleContainer(const Program& program);

} // namespace SR::Backend::DXIL
