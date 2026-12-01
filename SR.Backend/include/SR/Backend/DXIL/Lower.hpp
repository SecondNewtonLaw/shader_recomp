#pragma once

#include <string>

#include "SR/Common/Diagnostic.hpp"
#include "SR/Common/IL/Module.hpp"

namespace SR::Backend::DXIL {

// Lower a compute module to DXIL as LLVM IR text, built through the DXIL IR
// wrapper in IR.hpp. The text carries the dx.op declarations it uses and the
// metadata a compute shader needs, so it can be assembled with llvm-as and wrapped
// in a DXBC container.
[[nodiscard]] Result<std::string> LowerToText(const IL::Module& module);

} // namespace SR::Backend::DXIL
