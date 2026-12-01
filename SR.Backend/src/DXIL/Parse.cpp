#include "SR/Backend/DXIL/Parse.hpp"

#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "BitcodeReader.hpp"

// Reads a module block's records into the shape the container, the validator and the
// retarget path talk about. It does not rebuild the IR: instructions are kept as
// their opcode and operands, which is enough to say what a module contains and what
// a rewrite would have to touch.

namespace SR::Backend::DXIL {
namespace {

constexpr unsigned kBlockModule = 8;
constexpr unsigned kBlockConstants = 11;
constexpr unsigned kBlockType = 17;
constexpr unsigned kBlockFunction = 12;
constexpr unsigned kBlockValueSymtab = 14;
constexpr unsigned kBlockMetadata = 15;

constexpr unsigned kModuleCodeTriple = 2;
constexpr unsigned kModuleCodeDataLayout = 3;
constexpr unsigned kModuleCodeGlobalVar = 7;
constexpr unsigned kModuleCodeFunction = 8;

constexpr unsigned kCstSetType = 1;
constexpr unsigned kCstNull = 2;
constexpr unsigned kCstUndef = 3;
constexpr unsigned kCstInteger = 4;

constexpr unsigned kFunctionDeclareBlocks = 1;

constexpr unsigned kVstEntry = 1;

constexpr unsigned kMdString = 1;
constexpr unsigned kMdValue = 2;
constexpr unsigned kMdNode = 3;
constexpr unsigned kMdName = 4;
constexpr unsigned kMdNamedNode = 10;

std::string AsText(const std::vector<std::uint64_t>& values)
{
    std::string text;
    text.reserve(values.size());
    for (const std::uint64_t value : values)
        text.push_back(static_cast<char>(value));
    return text;
}

struct Constant
{
    enum class Kind : std::uint8_t
    {
        Other,
        Null,
        Undef,
        Integer,
    };

    Kind kind = Kind::Other;
    std::int64_t value = 0;
};

struct MetadataEntry
{
    enum class Kind : std::uint8_t
    {
        String,
        Value,
        Node,
    };

    Kind kind = Kind::Node;
    std::string text;                  // String
    unsigned valueIndex = 0;           // Value, an index into the constant list
    std::vector<unsigned> operands;    // Node, metadata ids with zero for null
};

} // namespace

std::string_view InstructionName(unsigned code)
{
    switch (code)
    {
    case 1:
        return "declareblocks";
    case 2:
        return "binop";
    case 3:
        return "cast";
    case 4:
        return "getelementptr.old";
    case 5:
        return "select";
    case 6:
        return "extractelement";
    case 7:
        return "insertelement";
    case 8:
        return "shufflevector";
    case 9:
        return "cmp";
    case 10:
        return "ret";
    case 11:
        return "br";
    case 12:
        return "switch";
    case 13:
        return "invoke";
    case 15:
        return "unreachable";
    case 16:
        return "phi";
    case 19:
        return "alloca";
    case 20:
        return "load";
    case 23:
        return "vaarg";
    case 24:
        return "store.old";
    case 26:
        return "extractvalue";
    case 27:
        return "insertvalue";
    case 28:
        return "cmp2";
    case 29:
        return "select.vector";
    case 30:
        return "getelementptr.inbounds.old";
    case 31:
        return "indirectbr";
    case 34:
        return "call";
    case 36:
        return "fence";
    case 38:
        return "atomicrmw";
    case 39:
        return "resume";
    case 41:
        return "load.atomic";
    case 43:
        return "getelementptr";
    case 44:
        return "store";
    case 45:
        return "store.atomic";
    case 46:
        return "cmpxchg";
    default:
        return "unknown";
    }
}

Result<ParsedModule> ParseModule(std::span<const std::uint8_t> bitcode)
{
    if (!BitcodeReader::IsBitcode(bitcode))
        return std::unexpected(Diagnostic::Error("SR-DXIL-040", "the program part is not an LLVM bitstream", 0));

    BitcodeReader reader(bitcode);
    if (!reader.Start())
        return std::unexpected(Diagnostic::Error("SR-DXIL-040", "the program part is not an LLVM bitstream", 0));

    ParsedModule module;
    std::vector<Constant> constants;
    std::vector<MetadataEntry> metadata;
    std::vector<std::string> valueNames;

    // Every module-level value, in order, then the functions among them.
    std::vector<unsigned> moduleValueIds;
    std::vector<unsigned> functionValueIds;
    std::vector<unsigned> definitionOrder;
    std::vector<std::string> shaderModelParts;
    unsigned namedEntryFunction = 0;
    bool hasEntryFunction = false;

    unsigned blockId = 0;
    // Leaving a block returns to its parent, so the parser knows which block the
    // next record belongs to.
    std::vector<unsigned> blockStack;
    unsigned currentFunction = ~0u;
    unsigned nextDefinition = 0;
    unsigned valueCount = 0;
    unsigned blockMetadata = 0;

    for (;;)
    {
        const BitcodeItem item = reader.Next();
        if (item.event == BitcodeEvent::End)
            break;
        if (item.event == BitcodeEvent::Problem)
            return std::unexpected(Diagnostic::Error("SR-DXIL-042", item.problem, 0));

        if (item.event == BitcodeEvent::EnterBlock)
        {
            blockStack.push_back(blockId);
            blockId = item.blockId;
            if (blockId == kBlockFunction)
            {
                // Bodies follow the module records in definition order.
                currentFunction = nextDefinition < definitionOrder.size() ? definitionOrder[nextDefinition] : ~0u;
                ++nextDefinition;
            }
            continue;
        }
        if (item.event == BitcodeEvent::ExitBlock)
        {
            blockId = blockStack.empty() ? 0u : blockStack.back();
            if (!blockStack.empty())
                blockStack.pop_back();
            continue;
        }

        const std::vector<std::uint64_t>& values = item.values;

        if (blockId == kBlockModule)
        {
            switch (item.code)
            {
            case kModuleCodeTriple:
                module.triple = AsText(values);
                break;
            case kModuleCodeDataLayout:
                module.dataLayout = AsText(values);
                break;
            case kModuleCodeGlobalVar:
                moduleValueIds.push_back(valueCount++); // a value, but not a function
                break;
            case kModuleCodeFunction:
            {
                moduleValueIds.push_back(valueCount);
                functionValueIds.push_back(valueCount);
                ++valueCount;

                DxilFunction function;
                // FUNCTION: [type, callingconv, isproto, ...]
                function.declaration = values.size() > 2 && values[2] != 0;
                if (!function.declaration)
                    definitionOrder.push_back(static_cast<unsigned>(module.functions.size()));
                module.functions.push_back(std::move(function));
                break;
            }
            default:
                break;
            }
            continue;
        }

        if (blockId == kBlockType && item.code == 1 && !values.empty())
        {
            module.types = static_cast<unsigned>(values.front());
            continue;
        }

        if (blockId == kBlockConstants)
        {
            if (item.code == kCstSetType)
                continue;
            Constant constant;
            if (item.code == kCstNull)
                constant.kind = Constant::Kind::Null;
            else if (item.code == kCstUndef)
                constant.kind = Constant::Kind::Undef;
            else if (item.code == kCstInteger && !values.empty())
            {
                // Integers are stored sign-rotated: value << 1 with the low bit set
                // for negatives.
                const auto encoded = static_cast<std::int64_t>(values.front());
                constant.kind = Constant::Kind::Integer;
                constant.value = (encoded & 1) ? -((encoded + 1) >> 1) : (encoded >> 1);
            }
            constants.push_back(constant);
            continue;
        }

        if (blockId == kBlockFunction)
        {
            if (item.code == kFunctionDeclareBlocks)
            {
                if (currentFunction < module.functions.size() && !values.empty())
                {
                    module.functions[currentFunction].declaration = false;
                    module.functions[currentFunction].blocks = static_cast<unsigned>(values.front());
                }
                continue;
            }

            if (currentFunction < module.functions.size())
                module.functions[currentFunction].instructions.push_back(DxilInstruction{item.code, values});
            continue;
        }

        if (blockId == kBlockValueSymtab)
        {
            if (item.code == kVstEntry && !values.empty())
            {
                const auto id = static_cast<unsigned>(values.front());
                if (id >= valueNames.size())
                    valueNames.resize(id + 1);
                valueNames[id] = AsText(std::vector<std::uint64_t>(values.begin() + 1, values.end()));
            }
            continue;
        }

        if (blockId == kBlockMetadata)
        {
            switch (item.code)
            {
            case kMdString:
            {
                MetadataEntry entry;
                entry.kind = MetadataEntry::Kind::String;
                entry.text = AsText(values);
                metadata.push_back(std::move(entry));
                break;
            }
            case kMdValue:
            {
                MetadataEntry entry;
                entry.kind = MetadataEntry::Kind::Value;
                if (values.size() >= 2)
                    entry.valueIndex = static_cast<unsigned>(values[1]);
                metadata.push_back(std::move(entry));
                break;
            }
            case kMdNode:
            {
                MetadataEntry entry;
                entry.kind = MetadataEntry::Kind::Node;
                entry.operands.assign(values.begin(), values.end());
                metadata.push_back(std::move(entry));
                break;
            }
            case kMdName:
            {
                const std::string name = AsText(values);
                // The node that follows belongs to this name.
                blockMetadata = 0;
                if (name == "dx.shaderModel" || name == "dx.entryPoints")
                    blockMetadata = name == "dx.shaderModel" ? 1u : 2u;
                break;
            }
            case kMdNamedNode:
            {
                if (values.empty())
                    break;
                const unsigned id = static_cast<unsigned>(values.front());
                if (id >= metadata.size() || metadata[id].kind != MetadataEntry::Kind::Node)
                    break;

                const MetadataEntry& node = metadata[id];
                if (blockMetadata == 1 && node.operands.size() >= 3)
                {
                    // [!"cs", i32 major, i32 minor]
                    const unsigned stage = node.operands[0];
                    const unsigned major = node.operands[1];
                    const unsigned minor = node.operands[2];
                    if (stage > 0 && stage - 1 < metadata.size() && metadata[stage - 1].kind == MetadataEntry::Kind::String)
                        shaderModelParts.push_back(metadata[stage - 1].text);
                    const auto number = [&](unsigned operand) -> long long {
                        if (operand == 0 || operand - 1 >= metadata.size())
                            return 0;
                        const MetadataEntry& entry = metadata[operand - 1];
                        if (entry.kind != MetadataEntry::Kind::Value)
                            return 0;
                        if (entry.valueIndex < moduleValueIds.size() ||
                            entry.valueIndex >= moduleValueIds.size() + constants.size())
                            return 0;
                        const std::size_t index = static_cast<std::size_t>(entry.valueIndex) - moduleValueIds.size();
                        return index < constants.size() ? constants[index].value : 0;
                    };
                    shaderModelParts.push_back(std::to_string(number(major)) + "." + std::to_string(number(minor)));
                }
                else if (blockMetadata == 2 && node.operands.size() >= 2)
                {
                    // [function, !"name", ...]
                    const unsigned name = node.operands[1];
                    if (name > 0 && name - 1 < metadata.size() && metadata[name - 1].kind == MetadataEntry::Kind::String)
                        module.entryPoint = metadata[name - 1].text;

                    if (node.operands[0] > 0 && node.operands[0] - 1 < metadata.size() &&
                        metadata[node.operands[0] - 1].kind == MetadataEntry::Kind::Value)
                    {
                        hasEntryFunction = true;
                        namedEntryFunction = metadata[node.operands[0] - 1].valueIndex;
                    }
                }
                blockMetadata = 0;
                break;
            }
            default:
                break;
            }
            continue;
        }

    }

    // Names and the definition flag come from the value ids the symtab and the body
    // blocks settled on.
    for (std::size_t index = 0; index < module.functions.size() && index < functionValueIds.size(); ++index)
    {
        const unsigned id = functionValueIds[index];
        if (id < valueNames.size())
            module.functions[index].name = valueNames[id];
        if (module.entryPoint.empty() && hasEntryFunction && id == namedEntryFunction)
            module.entryPoint = module.functions[index].name;
    }

    if (shaderModelParts.size() >= 2)
        module.shaderModel = shaderModelParts[0] + " " + shaderModelParts[1];

    module.constants = static_cast<unsigned>(constants.size());
    return module;
}

std::string DumpModule(const ParsedModule& module)
{
    std::string text;
    text += "triple:        " + module.triple + "\n";
    text += "shader model:  " + (module.shaderModel.empty() ? "<unknown>" : module.shaderModel) + "\n";
    text += "entry:         " + (module.entryPoint.empty() ? "<none>" : module.entryPoint) + "\n";
    text += "constants:     " + std::to_string(module.constants) + "\n";

    std::size_t defined = 0;
    for (const DxilFunction& function : module.functions)
    {
        if (!function.declaration)
            ++defined;
    }
    text += "functions:     " + std::to_string(module.functions.size()) + " (" + std::to_string(defined) +
            " defined)\n";

    for (const DxilFunction& function : module.functions)
    {
        const std::string name = function.name.empty() ? "<unnamed>" : function.name;
        if (function.declaration)
        {
            text += "declare " + name + "\n";
            continue;
        }

        text += "define " + name + "  " + std::to_string(function.blocks) + " blocks, " +
                std::to_string(function.instructions.size()) + " instructions\n";
        for (const DxilInstruction& instruction : function.instructions)
        {
            text += "  " + std::string(InstructionName(instruction.code));
            for (const std::uint64_t operand : instruction.operands)
                text += " " + std::to_string(operand);
            text += "\n";
        }
    }

    return text;
}

} // namespace SR::Backend::DXIL
