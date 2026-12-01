#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "SR/Common/Diagnostic.hpp"
#include "SR/Common/IL/Module.hpp"

namespace SR::Backend::DXIL {

// Lower a compute module to DXIL as LLVM IR text, built through the DXIL IR
// wrapper in IR.hpp. The text carries the dx.op declarations it uses and the
// metadata a compute shader needs, so it can be assembled with llvm-as and wrapped
// in a DXBC container.
[[nodiscard]] Result<std::string> LowerToText(const IL::Module& module);

struct ContainerOptions
{
    // The entry point the container names, which has to be the PSO's entry name.
    std::string entry = "main";
    // The shader model to declare, 60..68. The module's features decide the
    // lowest model that can hold them; this states the one to emit.
    std::uint32_t shaderModel = 60;
    bool compute = true;
};

// Lower a module and wrap it in the DXBC container D3D12 takes as
// D3D12_SHADER_BYTECODE. The bitcode is written in process, in the dialect a DXIL
// container carries; nothing is shelled out to dxc or llvm-as.
[[nodiscard]] Result<std::vector<std::uint8_t>> LowerToContainer(const IL::Module& module,
                                                                 const ContainerOptions& options);

} // namespace SR::Backend::DXIL
