#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "SR/Common/Diagnostic.hpp"

namespace SR::Backend::DXIL {

struct DxilInstruction
{
    unsigned code = 0;                 // FUNC_CODE_* from LLVMBitCodes.h
    std::vector<std::uint64_t> operands;
};

struct DxilFunction
{
    std::string name;
    bool declaration = true;
    unsigned blocks = 0;
    std::vector<DxilInstruction> instructions;
};

// A parsed DXIL module: what the container and the validator talk about, without
// the IR being rebuilt. This is the reading half the retarget path needs before it
// can rewrite an instruction.
struct ParsedModule
{
    std::string triple;
    std::string dataLayout;
    std::string shaderModel;  // "cs 6.5", from !dx.shaderModel
    std::string entryPoint;   // from !dx.entryPoints
    unsigned types = 0;
    unsigned constants = 0;
    std::vector<DxilFunction> functions;
};

// Parse a bitcode module into the records that matter. Anything the records do not
// state is left empty rather than invented.
[[nodiscard]] Result<ParsedModule> ParseModule(std::span<const std::uint8_t> bitcode);

// The opcode name a function-body record uses.
[[nodiscard]] std::string_view InstructionName(unsigned code);

// A text form of what was parsed, one line per function and one per instruction.
[[nodiscard]] std::string DumpModule(const ParsedModule& module);

} // namespace SR::Backend::DXIL
