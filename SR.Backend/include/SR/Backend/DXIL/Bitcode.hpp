#pragma once

#include <cstdint>
#include <vector>

#include "SR/Backend/DXIL/IR.hpp"

namespace SR::Backend::DXIL {

// Serialize a program to LLVM bitcode, in the dialect a DXIL container carries:
// module version 1 (relative value ids), the type block with typed pointers, and
// the dx.* metadata the runtime validates. No abbreviation tables are emitted, so
// every record is a plain UNABBREV_RECORD.
[[nodiscard]] std::vector<std::uint8_t> WriteBitcode(const Program& program);

} // namespace SR::Backend::DXIL
