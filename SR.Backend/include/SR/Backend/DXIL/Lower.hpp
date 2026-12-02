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

// The D3D12 side of a console retarget. A console shader writes through raw GPU
// virtual addresses, which no dx.op store can address; the layer tracks those
// ranges and appends two root parameters to the PSO - a root SRV table of 16-byte
// entries (base VA, size, UAV slot) and a UAV descriptor table - at indices after
// the title's own parameters. The store rewrite reads the first to find the range
// covering the address and the second to get the handle for its UAV slot.
struct VaBinding
{
    // The root SRV index of the range table, whose entries are
    // { u64 baseVa; u32 sizeBytes; u32 uavSlot; }.
    std::uint32_t tableRootIndex = 0;
    std::uint32_t tableCapacity = 0;
    // The root UAV descriptor table index, indexed by an entry's uavSlot.
    std::uint32_t uavRangeRootIndex = 0;
    std::uint32_t uavCapacity = 0;
};

struct ContainerOptions
{
    // The entry point the container names, which has to be the PSO's entry name.
    std::string entry = "main";
    // The shader model to declare, 60..68. The module's features decide the
    // lowest model that can hold them; this states the one to emit.
    std::uint32_t shaderModel = 60;
    bool compute = true;
    // The VA-to-handle table a console retarget's stores are rewritten against.
    // Capacity 0 means the layer supplies none, and a console store is refused.
    VaBinding vaBinding;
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

// Read every record of a container's DXIL module and write them back, then sign the
// result. Nothing is changed: this is the rewriter's own proof, since a module that
// survives the decode and the renumbering still validates.
[[nodiscard]] Result<std::vector<std::uint8_t>> RewriteContainer(const std::vector<std::uint8_t>& source);

// The DXIL bitstream's block tree for a container: every block id with the number of its
// entries, nested. Placement decisions hang off this structure.
[[nodiscard]] Result<std::string> DumpContainerBlocks(const std::vector<std::uint8_t>& source);

// Append an unused i32 constant to the container's module and sign it. This is the
// adder's own proof: appending one value below the instruction region must shift every
// constant reference, and a module that still validates proves the shift is right.
[[nodiscard]] Result<std::vector<std::uint8_t>> AppendConstantProbe(const std::vector<std::uint8_t>& source);

// Append %dx.types.ResBind to the container's module and sign it: the type the two
// handles of the VA binding are created from, added to a module that never had it.
[[nodiscard]] Result<std::vector<std::uint8_t>> AppendTypeProbe(const std::vector<std::uint8_t>& source);

// Duplicate one instruction of the container's module and insert it after itself,
// then sign. This is the rewriter's insertion path under the validator: every
// reference that follows the insertion has to be shifted or the module is refused.
[[nodiscard]] Result<std::vector<std::uint8_t>> InsertProbeContainer(const std::vector<std::uint8_t>& source);

// D3D12 refuses a container whose header digest it did not see written: a zero
// digest is reported as an unsigned shader and any other mismatch as a corrupt
// one. The digest is written by dxil.dll, the validator the runtime ships with, so
// this runs the container through that validator and returns the signed bytes.
// The library is loaded and called in process; nothing is spawned. A container
// that the validator refuses comes back as SR-DXIL-031 carrying its message, and a
// missing dxil.dll as SR-DXIL-030.
[[nodiscard]] Result<std::vector<std::uint8_t>> SignContainer(const std::vector<std::uint8_t>& container);

} // namespace SR::Backend::DXIL
