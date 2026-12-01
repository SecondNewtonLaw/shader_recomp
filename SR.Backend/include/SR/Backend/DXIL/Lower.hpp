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

// Retarget an existing DXIL container instead of recompiling it: take the program
// part's bitcode, rewrite its target triple to dxil-ms-dx, drop the named metadata
// DXIL does not define, keep every dx.op, UAV and groupshared call, wrap the result
// in a PC container with the source's reflection parts, and sign it. The module
// states its own entry point and shader model, so the options' entry, shaderModel
// and compute are not applied; only signing uses them. A construct the validator
// refuses comes back as SR-DXIL-031 carrying its message, which is how a console IR
// that is not standard DXIL is reported rather than papered over.
[[nodiscard]] Result<std::vector<std::uint8_t>> RetargetContainer(const std::vector<std::uint8_t>& source,
                                                                const ContainerOptions& options);

// D3D12 refuses a container whose header digest it did not see written: a zero
// digest is reported as an unsigned shader and any other mismatch as a corrupt
// one. The digest is written by dxil.dll, the validator the runtime ships with, so
// this runs the container through that validator and returns the signed bytes.
// The library is loaded and called in process; nothing is spawned. A container
// that the validator refuses comes back as SR-DXIL-031 carrying its message, and a
// missing dxil.dll as SR-DXIL-030.
[[nodiscard]] Result<std::vector<std::uint8_t>> SignContainer(const std::vector<std::uint8_t>& container);

} // namespace SR::Backend::DXIL
