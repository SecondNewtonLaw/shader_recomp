#include "SR/Backend/DXIL/VaBinding.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "SR/Backend/DXIL/Rewrite.hpp"

// Lowering for the console memory intrinsics. A console module reads and writes
// through raw GPU virtual addresses; DXIL has no access that takes one, so each call
// becomes a lookup of the address in a sorted range table followed by an access
// through the typed UAV the table names. Both bindings are reached with
// createHandleFromBinding, the shader model 6.6 form: the legacy createHandle's
// validator folds the index and refuses a value that comes out of the table.
//
// The console load returns an anonymous struct, and DXIL refuses an instruction whose
// value is a structure literal. The result is therefore never built: the load's
// extractvalue users are answered from the components directly, and a store's
// insertvalue chain is flattened into its scalar sources.

namespace SR::Backend::DXIL {
namespace {

Diagnostic MakeError(std::string code, std::string message)
{
    return Diagnostic::Error(std::move(code), std::move(message), 0);
}

enum : unsigned
{
    kModuleBlock = 8,
    kConstantsBlock = 11,
    kValueSymtabBlock = 14,
    kMetadataBlock = 15,
    kTypeBlock = 17,
};

enum : unsigned
{
    kMdString = 1,
    kMdValue = 2,
    kMdNode = 3,
    kMdName = 4,
    kMdDistinctNode = 5,
    kMdNamedNode = 10,
};

enum : unsigned
{
    kTypeNumEntry = 1,
    kTypeVoid = 2,
    kTypeInteger = 7,
    kTypeArray = 11,
    kTypeVector = 12,
    kTypeStructName = 19,
    kTypeFunction = 21,
};

enum : unsigned
{
    kCstSetType = 1,
    kCstNull = 2,
    kCstUndef = 3,
    kCstInteger = 4,
    kCstWideInteger = 5,
    kCstAggregate = 7,
};

enum : unsigned
{
    kFuncBinop = 2,
    kFuncCast = 3,
    kFuncExtractVal = 26,
    kFuncInsertVal = 27,
    kFuncCmp = 28,
    kFuncSelect = 29,
    kFuncCall = 34,
    // Encoded BINOP_* values, not Instruction::BinaryOps.
    kBinAdd = 0,
    kBinSub = 1,
    kBinLShr = 8,
    kBinAnd = 10,
    kBinOr = 11,
    kCmpEq = 32,
    kCmpNe = 33,
    kCmpUgt = 34,
    kCmpUlt = 36,
    kCmpUle = 37,
    kCastTrunc = 0,
    kAllOnes = 0xFFFFFFFFu,
    kExplicitFunctionType = 1u << 15,
    kOpBufferLoad = 68,
    kOpBufferStore = 69,
    kOpAnnotateHandle = 216,
    kOpCreateHandleFromBinding = 217,
};

RewriteBlock* FindChild(RewriteBlock& block, unsigned id)
{
    for (RewriteBlock::Entry& entry : block.entries)
    {
        if (entry.isBlock && entry.block->id == id)
            return entry.block.get();
    }
    return nullptr;
}

// ---------------------------------------------------------------- type scanning

struct Types
{
    unsigned int1 = 0;
    unsigned int8 = 0;
    unsigned int32 = 0;
    unsigned int64 = 0;
    unsigned voidType = 0;
    std::map<unsigned, unsigned> functionReturn;
    std::map<unsigned, std::vector<unsigned>> functionParams;
};

Result<Types> ScanTypes(RewriteModule& module)
{
    RewriteBlock* moduleBlock = FindChild(module.root, kModuleBlock);
    RewriteBlock* types = moduleBlock ? FindChild(*moduleBlock, kTypeBlock) : nullptr;
    if (types == nullptr)
        return std::unexpected(MakeError("SR-DXIL-089", "the module has no type block"));

    Types result;
    unsigned id = 0;
    for (const RewriteBlock::Entry& entry : types->entries)
    {
        if (entry.isBlock)
            continue;
        const unsigned code = entry.record.code;
        if (code == kTypeNumEntry || code == kTypeStructName)
            continue;
        if (code == kTypeFunction && entry.record.values.size() >= 2)
        {
            result.functionReturn[id] = static_cast<unsigned>(entry.record.values[1]);
            std::vector<unsigned> parameters;
            for (std::size_t index = 2; index < entry.record.values.size(); ++index)
                parameters.push_back(static_cast<unsigned>(entry.record.values[index]));
            result.functionParams[id] = std::move(parameters);
        }
        if (code == kTypeVoid)
            result.voidType = id;
        if (code == kTypeInteger && !entry.record.values.empty())
        {
            switch (entry.record.values[0])
            {
            case 1: result.int1 = id; break;
            case 8: result.int8 = id; break;
            case 32: result.int32 = id; break;
            case 64: result.int64 = id; break;
            default: break;
            }
        }
        ++id;
    }

    if (result.int1 == 0 || result.int8 == 0 || result.int32 == 0 || result.int64 == 0)
        return std::unexpected(MakeError("SR-DXIL-090", "the module lacks an integer type the rewrite needs"));
    return result;
}

std::map<unsigned, std::string> ReadNames(RewriteModule& module)
{
    std::map<unsigned, std::string> names;
    RewriteBlock* moduleBlock = FindChild(module.root, kModuleBlock);
    RewriteBlock* symbols = moduleBlock ? FindChild(*moduleBlock, kValueSymtabBlock) : nullptr;
    if (symbols == nullptr)
        return names;
    for (const RewriteBlock::Entry& entry : symbols->entries)
    {
        if (entry.isBlock || entry.record.code != 1 || entry.record.values.empty())
            continue;
        names[static_cast<unsigned>(entry.record.values[0])].assign(
            entry.record.values.begin() + 1, entry.record.values.end());
    }
    return names;
}

unsigned FindName(const std::map<unsigned, std::string>& names, const std::string& name)
{
    for (const auto& [id, text] : names)
    {
        if (text == name)
            return id;
    }
    return ~0u;
}

// --------------------------------------------------------------------- constants

std::uint64_t Unrotate(std::uint64_t value)
{
    return (value & 1) != 0 ? ~(value >> 1) : (value >> 1);
}

struct Constants
{
    std::map<std::pair<unsigned, std::uint64_t>, unsigned> integers;
    std::map<unsigned, unsigned> undefs;
    std::map<unsigned, std::vector<std::uint64_t>> aggregates;
    std::map<unsigned, std::uint64_t> integerAt;

    [[nodiscard]] unsigned Get(unsigned type, std::uint64_t bits) const
    {
        const auto found = integers.find({type, bits});
        return found == integers.end() ? 0 : found->second;
    }
    [[nodiscard]] unsigned Undef(unsigned type) const
    {
        const auto found = undefs.find(type);
        return found == undefs.end() ? 0 : found->second;
    }
};

Result<Constants> ScanConstants(RewriteModule& module)
{
    RewriteBlock* moduleBlock = FindChild(module.root, kModuleBlock);
    RewriteBlock* block = moduleBlock ? FindChild(*moduleBlock, kConstantsBlock) : nullptr;
    if (moduleBlock == nullptr || block == nullptr)
        return std::unexpected(MakeError("SR-DXIL-091", "the module has no constants block"));

    unsigned first = 0;
    for (const RewriteBlock::Entry& entry : moduleBlock->entries)
    {
        if (!entry.isBlock && (entry.record.code == 7 || entry.record.code == 8))
            ++first;
    }

    Constants result;
    unsigned type = 0;
    unsigned id = first;
    for (const RewriteBlock::Entry& entry : block->entries)
    {
        if (entry.isBlock)
            continue;
        const unsigned code = entry.record.code;
        if (code == kCstSetType)
        {
            if (!entry.record.values.empty())
                type = static_cast<unsigned>(entry.record.values.front());
            continue;
        }
        if (code == kCstInteger && !entry.record.values.empty())
        {
            const std::uint64_t bits = Unrotate(entry.record.values.front());
            result.integers[{type, bits}] = id;
            result.integerAt[id] = bits;
        }
        else if (code == kCstWideInteger && !entry.record.values.empty())
        {
            result.integers[{type, entry.record.values.front()}] = id;
            result.integerAt[id] = entry.record.values.front();
        }
        else if (code == kCstNull)
        {
            result.integers[{type, 0}] = id;
            result.integerAt[id] = 0;
        }
        else if (code == kCstUndef)
            result.undefs[type] = id;
        else if (code == kCstAggregate)
            result.aggregates[id] = entry.record.values;
        ++id;
    }
    return result;
}

// A function body carries its own constants block; its values are numbered after the
// module's, before the instructions. A console call often names one of these.
struct LocalConstants
{
    std::map<unsigned, std::uint64_t> integers;
    std::map<unsigned, std::vector<std::uint64_t>> aggregates;
    std::set<unsigned> undefs;
};

LocalConstants ScanBodyConstants(RewriteBlock& body, unsigned start)
{
    LocalConstants result;
    unsigned type = 0;
    unsigned id = start;
    for (RewriteBlock::Entry& entry : body.entries)
    {
        if (!entry.isBlock || entry.block->id != kConstantsBlock)
            continue;
        for (RewriteBlock::Entry& record : entry.block->entries)
        {
            if (record.isBlock)
                continue;
            const unsigned code = record.record.code;
            if (code == kCstSetType)
            {
                if (!record.record.values.empty())
                    type = static_cast<unsigned>(record.record.values.front());
                continue;
            }
            (void)type;
            if (code == kCstInteger && !record.record.values.empty())
                result.integers[id] = Unrotate(record.record.values.front());
            else if (code == kCstWideInteger && !record.record.values.empty())
                result.integers[id] = record.record.values.front();
            else if (code == kCstNull)
                result.integers[id] = 0;
            else if (code == kCstUndef)
                result.undefs.insert(id);
            else if (code == kCstAggregate)
                result.aggregates[id] = record.record.values;
            ++id;
        }
    }
    return result;
}

Result<unsigned> EnsureInteger(RewriteModule& module, Constants& constants, unsigned type,
                               std::uint64_t bits)
{
    const unsigned found = constants.Get(type, bits);
    if (found != 0)
        return found;
    const auto appended = AppendIntConstant(module, type, bits);
    if (!appended)
        return std::unexpected(appended.error());
    const auto base = ValueBase(module);
    if (!base)
        return std::unexpected(base.error());
    const unsigned id = *base - 1;
    constants.integers[{type, bits}] = id;
    return id;
}

Result<unsigned> EnsureUndef(RewriteModule& module, Constants& constants, unsigned type)
{
    const unsigned found = constants.Undef(type);
    if (found != 0)
        return found;
    const auto appended = AppendUndefConstant(module, type);
    if (!appended)
        return std::unexpected(appended.error());
    const auto base = ValueBase(module);
    if (!base)
        return std::unexpected(base.error());
    const unsigned id = *base - 1;
    constants.undefs[type] = id;
    return id;
}

Result<unsigned> EnsureAggregate(RewriteModule& module, Constants& constants, unsigned type,
                                 const std::vector<unsigned>& elements)
{
    for (const auto& [id, values] : constants.aggregates)
    {
        if (values.size() != elements.size())
            continue;
        bool match = true;
        for (std::size_t index = 0; match && index < elements.size(); ++index)
            match = values[index] == elements[index];
        if (match)
            return id;
    }

    const auto appended = AppendStructConstant(module, type, elements);
    if (!appended)
        return std::unexpected(appended.error());
    return *appended;
}

// ---------------------------------------------------------------------- metadata

enum class MdKind
{
    String,
    Value,
    Node,
};

struct MdEntry
{
    MdKind kind = MdKind::Node;
    unsigned typeId = 0;
    unsigned valueId = 0;
    std::vector<std::uint64_t> operands;
    std::size_t record = 0;
};

struct NamedMd
{
    std::string name;
    std::vector<std::uint64_t> operands; // zero-based metadata ids
};

struct Metadata
{
    RewriteBlock* block = nullptr;
    std::vector<MdEntry> entries;
    std::vector<NamedMd> named;

    [[nodiscard]] unsigned AddValue(unsigned typeId, unsigned valueId)
    {
        RewriteBlock::Entry record;
        record.isBlock = false;
        record.record.code = kMdValue;
        record.record.values = {typeId, valueId};
        block->entries.push_back(std::move(record));

        MdEntry entry;
        entry.kind = MdKind::Value;
        entry.typeId = typeId;
        entry.valueId = valueId;
        entry.record = block->entries.size() - 1;
        entries.push_back(std::move(entry));
        return static_cast<unsigned>(entries.size());
    }

    [[nodiscard]] unsigned AddString(const std::string& text)
    {
        RewriteBlock::Entry record;
        record.isBlock = false;
        record.record.code = kMdString;
        for (const char character : text)
            record.record.values.push_back(static_cast<unsigned char>(character));
        block->entries.push_back(std::move(record));

        MdEntry entry;
        entry.kind = MdKind::String;
        entry.record = block->entries.size() - 1;
        entries.push_back(std::move(entry));
        return static_cast<unsigned>(entries.size());
    }

    [[nodiscard]] unsigned AddNode(std::vector<std::uint64_t> operands)
    {
        RewriteBlock::Entry record;
        record.isBlock = false;
        record.record.code = kMdNode;
        record.record.values = operands;
        block->entries.push_back(std::move(record));

        MdEntry entry;
        entry.kind = MdKind::Node;
        entry.operands = std::move(operands);
        entry.record = block->entries.size() - 1;
        entries.push_back(std::move(entry));
        return static_cast<unsigned>(entries.size());
    }

    void AppendOperand(unsigned nodeId, std::uint64_t operand)
    {
        MdEntry& node = entries[nodeId - 1];
        node.operands.push_back(operand);
        block->entries[node.record].record.values = node.operands;
    }

    void SetOperand(unsigned nodeId, std::size_t position, std::uint64_t operand)
    {
        MdEntry& node = entries[nodeId - 1];
        if (position >= node.operands.size())
            return;
        node.operands[position] = operand;
        block->entries[node.record].record.values = node.operands;
    }

    void SetValue(unsigned valueNodeId, unsigned valueId)
    {
        MdEntry& entry = entries[valueNodeId - 1];
        entry.valueId = valueId;
        block->entries[entry.record].record.values[1] = valueId;
    }
};

Result<Metadata> ParseMetadata(RewriteModule& module)
{
    RewriteBlock* moduleBlock = FindChild(module.root, kModuleBlock);
    RewriteBlock* block = moduleBlock ? FindChild(*moduleBlock, kMetadataBlock) : nullptr;
    if (block == nullptr)
        return std::unexpected(MakeError("SR-DXIL-080", "the module has no usable metadata block"));

    Metadata metadata;
    metadata.block = block;

    for (std::size_t index = 0; index < block->entries.size(); ++index)
    {
        RewriteBlock::Entry& record = block->entries[index];
        if (record.isBlock)
            continue;

        switch (record.record.code)
        {
        case kMdString:
        {
            MdEntry entry;
            entry.kind = MdKind::String;
            entry.record = index;
            metadata.entries.push_back(std::move(entry));
            break;
        }
        case kMdValue:
        {
            if (record.record.values.size() < 2)
                return std::unexpected(MakeError("SR-DXIL-082", "a metadata value record is short"));
            MdEntry entry;
            entry.kind = MdKind::Value;
            entry.typeId = static_cast<unsigned>(record.record.values[0]);
            entry.valueId = static_cast<unsigned>(record.record.values[1]);
            entry.record = index;
            metadata.entries.push_back(std::move(entry));
            break;
        }
        case kMdNode:
        case kMdDistinctNode:
        {
            MdEntry entry;
            entry.kind = MdKind::Node;
            entry.operands = record.record.values;
            entry.record = index;
            metadata.entries.push_back(std::move(entry));
            break;
        }
        case kMdName:
        {
            NamedMd name;
            name.name.assign(record.record.values.begin(), record.record.values.end());
            if (index + 1 >= block->entries.size() ||
                block->entries[index + 1].record.code != kMdNamedNode)
                return std::unexpected(MakeError("SR-DXIL-083", "a metadata name has no node"));
            name.operands = block->entries[index + 1].record.values;
            metadata.named.push_back(std::move(name));
            ++index;
            break;
        }
        default:
            break;
        }
    }
    return metadata;
}

const NamedMd* FindNamed(const Metadata& metadata, const std::string& name)
{
    for (const NamedMd& entry : metadata.named)
    {
        if (entry.name == name)
            return &entry;
    }
    return nullptr;
}

// The named metadata record holds a zero-based id; node operands hold one-based ids.
Result<unsigned> NamedNodeId(const Metadata& metadata, const std::string& name)
{
    const NamedMd* named = FindNamed(metadata, name);
    if (named == nullptr || named->operands.empty())
        return std::unexpected(MakeError("SR-DXIL-105", "the module has no " + name + " metadata"));
    const std::uint64_t index = named->operands.front();
    if (index >= metadata.entries.size() || metadata.entries[index].kind != MdKind::Node)
        return std::unexpected(MakeError("SR-DXIL-106", "a metadata node is out of range"));
    return static_cast<unsigned>(index) + 1;
}

// ---------------------------------------------------------------------- PSV0

void AppendU32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

std::uint32_t ReadU32(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    std::uint32_t value = 0;
    if (offset + 4 <= bytes.size())
        std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

// The PSV resource record is { type, space, lower, upper, kind, flags }. The table is
// a typed SRV (3) of kind 10; the UAV range is a typed UAV (6) of kind 10.
Result<std::vector<std::uint8_t>> AddPsvResources(std::span<const std::uint8_t> psv,
                                                  const VaBindingContract& contract)
{
    if (psv.size() < 8)
        return std::unexpected(MakeError("SR-DXIL-092", "the pipeline validation record is short"));

    const std::size_t runtimeSize = ReadU32(psv, 0);
    std::size_t offset = 4 + runtimeSize;
    if (offset + 4 > psv.size())
        return std::unexpected(MakeError("SR-DXIL-093", "the runtime info runs past the record"));

    const std::uint32_t count = ReadU32(psv, offset);
    offset += 4;
    std::uint32_t bindSize = 0;
    if (count > 0)
    {
        bindSize = ReadU32(psv, offset);
        offset += 4;
    }
    if (bindSize < 24)
        return std::unexpected(MakeError("SR-DXIL-094", "the resource binding record predates this layout"));
    if (offset + static_cast<std::size_t>(count) * bindSize > psv.size())
        return std::unexpected(MakeError("SR-DXIL-095", "the resource bindings run past the record"));
    const std::size_t tail = offset + static_cast<std::size_t>(count) * bindSize;

    std::vector<std::uint8_t> out;
    out.reserve(psv.size() + 2 * bindSize + 8);
    out.insert(out.end(), psv.begin(), psv.begin() + static_cast<std::ptrdiff_t>(4 + runtimeSize));
    AppendU32(out, count + 2);
    AppendU32(out, bindSize);

    const auto writeRecord = [&](std::uint32_t type, std::uint32_t space, std::uint32_t lower,
                                 std::uint32_t upper, std::uint32_t kind) {
        AppendU32(out, type);
        AppendU32(out, space);
        AppendU32(out, lower);
        AppendU32(out, upper);
        AppendU32(out, kind);
        AppendU32(out, 0);
        for (std::uint32_t pad = 24; pad < bindSize; ++pad)
            out.push_back(0);
    };

    bool tableWritten = false;
    bool uavWritten = false;
    for (std::uint32_t index = 0; index < count; ++index)
    {
        const std::size_t recordOffset = offset + static_cast<std::size_t>(index) * bindSize;
        const std::uint32_t type = ReadU32(psv, recordOffset);
        if (!tableWritten && type > 5)
        {
            writeRecord(3, contract.tableSpace, 0, 0, 10);
            tableWritten = true;
        }
        if (!uavWritten && type > 7)
        {
            writeRecord(6, contract.uavSpace, 0, contract.uavCount - 1, 10);
            uavWritten = true;
        }
        out.insert(out.end(), psv.begin() + static_cast<std::ptrdiff_t>(recordOffset),
                   psv.begin() + static_cast<std::ptrdiff_t>(recordOffset + bindSize));
    }
    if (!tableWritten)
        writeRecord(3, contract.tableSpace, 0, 0, 10);
    if (!uavWritten)
        writeRecord(6, contract.uavSpace, 0, contract.uavCount - 1, 10);

    out.insert(out.end(), psv.begin() + static_cast<std::ptrdiff_t>(tail), psv.end());
    return out;
}

// ---------------------------------------------------------------------- codegen

struct Emitter
{
    std::vector<InsertedRecord> records;
    unsigned next = 0;

    unsigned Push(unsigned code, std::vector<std::uint64_t> values,
                  std::vector<unsigned> valueOperands, bool produces, unsigned trailing = ~0u)
    {
        InsertedRecord record;
        record.code = code;
        record.values = std::move(values);
        record.valueOperands = std::move(valueOperands);
        record.trailingValuesFrom = trailing;
        record.producesValue = produces;
        records.push_back(std::move(record));
        const unsigned id = next;
        if (produces)
            ++next;
        return id;
    }

    unsigned Call(unsigned functionType, unsigned callee, std::vector<std::uint64_t> arguments,
                  bool produces)
    {
        std::vector<std::uint64_t> values = {0, kExplicitFunctionType, functionType, callee};
        values.insert(values.end(), arguments.begin(), arguments.end());
        return Push(kFuncCall, std::move(values), {3}, produces, 4);
    }

    unsigned Binary(unsigned lhs, unsigned rhs, unsigned opcode)
    {
        return Push(kFuncBinop, {lhs, rhs, opcode}, {0, 1}, true);
    }

    unsigned Compare(unsigned lhs, unsigned rhs, unsigned predicate)
    {
        return Push(kFuncCmp, {lhs, rhs, predicate}, {0, 1}, true);
    }

    unsigned Select(unsigned condition, unsigned left, unsigned right)
    {
        return Push(kFuncSelect, {left, right, condition}, {0, 1, 2}, true);
    }

    unsigned Extract(unsigned aggregate, unsigned index)
    {
        return Push(kFuncExtractVal, {aggregate, index}, {0}, true);
    }

    unsigned Truncate(unsigned value, unsigned destination)
    {
        return Push(kFuncCast, {value, destination, kCastTrunc}, {0}, true);
    }
};

// The value id of the record at `entryIndex` in a body whose first value is
// `firstValue`, which is what a rewritten operand has to be measured from.
unsigned ValueIdAt(RewriteModule& module, RewriteBlock& body, unsigned firstValue,
                   std::size_t entryIndex)
{
    unsigned instruction = 0;
    for (std::size_t index = 0; index < entryIndex && index < body.entries.size(); ++index)
    {
        const RewriteBlock::Entry& entry = body.entries[index];
        if (entry.isBlock)
            continue;
        InstructionShape shape;
        if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
            continue;
        if (entry.record.code == kFuncCall && entry.record.values.size() > 2)
            shape.producesValue =
                FunctionTypeReturnsValue(module, static_cast<unsigned>(entry.record.values[2]));
        instruction += shape.producesValue ? 1 : 0;
    }
    return firstValue + instruction;
}

struct ExtractUse
{
    std::size_t entryIndex = 0;
    unsigned instruction = 0;
    unsigned component = 0;
};

struct Site
{
    std::size_t entryIndex = 0;
    unsigned instruction = 0;
    unsigned vaAbsolute = 0;
    unsigned valueAbsolute = 0;
    bool store = false;
    unsigned components = 1;
    std::vector<ExtractUse> uses;
    unsigned valueComponents[4] = {0, 0, 0, 0};
    // The insertvalue records that built the store's value, with the scalar each one
    // inserts; they are flattened and never produce a struct.
    std::vector<std::pair<std::size_t, unsigned>> chain;
};

struct BodyWork
{
    unsigned bodyIndex = 0;
    unsigned firstValue = 0;
    std::vector<Site> sites;
};

} // namespace

Result<VaBindingResult> BindVaAddresses(std::span<const std::uint8_t> bitcode,
                                        std::span<const std::uint8_t> psv0,
                                        const VaBindingContract& contract)
{
    auto module = ReadBitstream(bitcode);
    if (!module)
        return std::unexpected(module.error());

    RewriteBlock* moduleBlock = FindChild(module->root, kModuleBlock);
    if (moduleBlock == nullptr)
        return std::unexpected(MakeError("SR-DXIL-079", "the module block is missing"));

    std::map<unsigned, std::string> names = ReadNames(*module);
    std::vector<unsigned> consoleFunctions;
    for (const auto& [id, name] : names)
    {
        if (name.rfind("xbox.", 0) == 0)
            consoleFunctions.push_back(id);
    }
    if (consoleFunctions.empty())
    {
        VaBindingResult result;
        result.bitcode.assign(bitcode.begin(), bitcode.end());
        result.psv0.assign(psv0.begin(), psv0.end());
        return result;
    }
    if (contract.tableCapacity == 0)
        return std::unexpected(MakeError(
            "SR-DXIL-032", "console global memory needs a VA binding map, and the options carry none"));

    auto types = ScanTypes(*module);
    if (!types)
        return std::unexpected(types.error());

    // The declarations whose attributes the new ones borrow, and the handle type.
    const unsigned createTemplate = FindName(names, "dx.op.createHandle");
    const unsigned threadTemplate = FindName(names, "dx.op.threadId.i32");
    // createHandle is not always readnone; threadId is the readnone intrinsic a
    // compute shader always declares.
    const unsigned readNoneTemplate = threadTemplate != ~0u ? threadTemplate : createTemplate;
    const unsigned readTemplate = FindName(names, "dx.op.rawBufferLoad.i32");
    const unsigned writeTemplate = FindName(names, "dx.op.rawBufferStore.i32");
    if (readNoneTemplate == ~0u || readTemplate == ~0u)
        return std::unexpected(MakeError("SR-DXIL-104", "the module lacks the intrinsics the rewrite needs"));

    unsigned handleType = 0;
    if (createTemplate != ~0u && types->functionReturn.count(createTemplate) != 0)
        handleType = types->functionReturn[createTemplate];
    if (handleType == 0)
    {
        const auto named = FindNamedType(*module, "dx.types.Handle");
        if (!named || *named == ~0u)
            return std::unexpected(MakeError("SR-DXIL-104", "the module does not declare dx.types.Handle"));
        handleType = *named;
    }

    unsigned resRetType = 0;
    if (types->functionReturn.count(readTemplate) != 0)
        resRetType = types->functionReturn[readTemplate];
    if (resRetType == 0)
    {
        const auto named = FindNamedType(*module, "dx.types.ResRet.i32");
        if (!named || *named == ~0u)
            return std::unexpected(MakeError("SR-DXIL-104", "the module does not declare dx.types.ResRet.i32"));
        resRetType = *named;
    }

    // Types the created handles and their annotation need.
    unsigned resBindType = 0;
    {
        const auto named = FindNamedType(*module, "dx.types.ResBind");
        if (named && *named != ~0u)
            resBindType = *named;
        else
        {
            const auto added = AppendNamedStruct(
                *module, "dx.types.ResBind",
                {types->int32, types->int32, types->int32, types->int8});
            if (!added)
                return std::unexpected(added.error());
            resBindType = *added;
        }
    }
    unsigned propsType = 0;
    {
        const auto named = FindNamedType(*module, "dx.types.ResourceProperties");
        if (named && *named != ~0u)
            propsType = *named;
        else
        {
            const auto added = AppendNamedStruct(*module, "dx.types.ResourceProperties",
                                                 {types->int32, types->int32});
            if (!added)
                return std::unexpected(added.error());
            propsType = *added;
        }
    }

    // The resource class types the metadata names: Buffer<uint4> for the table and
    // [uavCount x RWBuffer<uint>] for the UAV range.
    unsigned tableClassType = 0;
    unsigned tablePtrType = 0;
    unsigned uavClassType = 0;
    unsigned uavPtrType = 0;
    {
        const auto named = FindNamedType(*module, "class.Buffer<vector<unsigned int, 4> >");
        if (named && *named != ~0u)
            tableClassType = *named;
        else
        {
            const auto vector = AppendVectorType(*module, types->int32, 4);
            if (!vector)
                return std::unexpected(vector.error());
            const auto added = AppendNamedStruct(*module, "class.Buffer<vector<unsigned int, 4> >", {*vector});
            if (!added)
                return std::unexpected(added.error());
            tableClassType = *added;
        }
        const auto tablePointer = AppendPointerType(*module, tableClassType);
        if (!tablePointer)
            return std::unexpected(tablePointer.error());
        tablePtrType = *tablePointer;

        const auto namedUav = FindNamedType(*module, "class.RWBuffer<unsigned int>");
        if (namedUav && *namedUav != ~0u)
            uavClassType = *namedUav;
        else
        {
            const auto added = AppendNamedStruct(*module, "class.RWBuffer<unsigned int>", {types->int32});
            if (!added)
                return std::unexpected(added.error());
            uavClassType = *added;
        }
        const auto array = AppendArrayType(*module, uavClassType, contract.uavCount);
        if (!array)
            return std::unexpected(array.error());
        const auto uavPointer = AppendPointerType(*module, *array);
        if (!uavPointer)
            return std::unexpected(uavPointer.error());
        uavPtrType = *uavPointer;
    }


    // Function types for the four intrinsics.
    const auto createType = AppendFunctionType(*module, handleType,
                                               {types->int32, resBindType, types->int32, types->int1});
    if (!createType)
        return std::unexpected(createType.error());
    const auto annotateType = AppendFunctionType(*module, handleType,
                                                 {types->int32, handleType, propsType});
    if (!annotateType)
        return std::unexpected(annotateType.error());
    const auto loadType = AppendFunctionType(*module, resRetType,
                                             {types->int32, handleType, types->int32, types->int32});
    if (!loadType)
        return std::unexpected(loadType.error());
    const auto storeType = AppendFunctionType(
        *module, types->voidType,
        {types->int32, handleType, types->int32, types->int32, types->int32, types->int32,
         types->int32, types->int32, types->int8});
    if (!storeType)
        return std::unexpected(storeType.error());


    // Declarations, cloned from the closest existing intrinsic so the attributes
    // (readnone, readonly, nounwind) stay correct.
    if (FindName(names, "dx.op.createHandleFromBinding") == ~0u)
    {
        const auto added = AppendFunctionDeclaration(*module, "dx.op.createHandleFromBinding",
                                                     *createType, readNoneTemplate);
        if (!added)
            return std::unexpected(added.error());
    }
    if (FindName(names, "dx.op.annotateHandle") == ~0u)
    {
        const auto added = AppendFunctionDeclaration(*module, "dx.op.annotateHandle",
                                                     *annotateType, readNoneTemplate);
        if (!added)
            return std::unexpected(added.error());
    }
    if (FindName(names, "dx.op.bufferLoad.i32") == ~0u)
    {
        const auto added = AppendFunctionDeclaration(*module, "dx.op.bufferLoad.i32",
                                                     *loadType, readTemplate);
        if (!added)
            return std::unexpected(added.error());
    }
    if (FindName(names, "dx.op.bufferStore.i32") == ~0u)
    {
        const unsigned storeTemplate = writeTemplate != ~0u ? writeTemplate : readTemplate;
        const auto added = AppendFunctionDeclaration(*module, "dx.op.bufferStore.i32",
                                                     *storeType, storeTemplate);
        if (!added)
            return std::unexpected(added.error());
    }


    // Constants. They are appended after the declarations so their ids stay put
    // through the rest of the pass.
    auto constants = ScanConstants(*module);
    if (!constants)
        return std::unexpected(constants.error());

    const auto constant = [&](unsigned type, std::uint64_t bits) -> Result<unsigned> {
        return EnsureInteger(*module, *constants, type, bits);
    };

    struct Needed
    {
        unsigned zero32 = 0, one32 = 0, two32 = 0, three32 = 0, five32 = 0, six32 = 0;
        unsigned ten32 = 0, fifteen32 = 0, uavUpper32 = 0, uavCount32 = 0, max32 = 0;
        unsigned nine64 = 0;
        unsigned zero8 = 0, one8 = 0, fifteen8 = 0;
        unsigned zero1 = 0, one1 = 0;
    } need;

    const auto require = [&](Result<unsigned> value, unsigned& slot) -> Result<void> {
        if (!value)
            return std::unexpected(value.error());
        slot = *value;
        return {};
    };

    if (auto status = require(constant(types->int32, 0), need.zero32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, 1), need.one32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, 2), need.two32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, 3), need.three32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, 5), need.five32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, 6), need.six32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, 10), need.ten32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, 15), need.fifteen32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, contract.uavCount - 1), need.uavUpper32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, contract.uavCount), need.uavCount32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int32, kAllOnes), need.max32); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int64, 32), need.nine64); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int8, 0), need.zero8); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int8, 1), need.one8); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int8, 15), need.fifteen8); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int1, 0), need.zero1); !status)
        return std::unexpected(status.error());
    if (auto status = require(constant(types->int1, 1), need.one1); !status)
        return std::unexpected(status.error());

    const Result<unsigned> opLoad = constant(types->int32, kOpBufferLoad);
    const Result<unsigned> opStore = constant(types->int32, kOpBufferStore);
    const Result<unsigned> opAnnotate = constant(types->int32, kOpAnnotateHandle);
    const Result<unsigned> opCreate = constant(types->int32, kOpCreateHandleFromBinding);
    const Result<unsigned> tablePropsValue = constant(types->int32, 1029);
    const Result<unsigned> uavPropsValue = constant(types->int32, 4106);
    const Result<unsigned> uavPropsMask = constant(types->int32, 261);
    for (const Result<unsigned>* value : {&opLoad, &opStore, &opAnnotate, &opCreate,
                                          &tablePropsValue, &uavPropsValue, &uavPropsMask})
    {
        if (!value->has_value())
            return std::unexpected(value->error());
    }


    const auto undefI32 = EnsureUndef(*module, *constants, types->int32);
    if (!undefI32)
        return std::unexpected(undefI32.error());

    const auto tableBind = EnsureAggregate(*module, *constants, resBindType,
                                           {need.zero32, need.zero32, need.fifteen32, need.zero8});
    const auto uavBind = EnsureAggregate(*module, *constants, resBindType,
                                         {need.zero32, need.uavUpper32, need.fifteen32, need.one8});
    const auto tableProps = EnsureAggregate(*module, *constants, propsType,
                                            {need.ten32, *tablePropsValue});
    const auto uavProps = EnsureAggregate(*module, *constants, propsType,
                                          {*uavPropsValue, *uavPropsMask});
    if (!tableBind || !uavBind || !tableProps || !uavProps)
    {
        const Diagnostic& error = !tableBind ? tableBind.error()
                                  : !uavBind ? uavBind.error()
                                  : !tableProps ? tableProps.error()
                                                : uavProps.error();
        return std::unexpected(error);
    }


    // Pointer values for the two resource metadata nodes.
    const auto tablePointerValue = EnsureUndef(*module, *constants, tablePtrType);
    const auto uavPointerValue = EnsureUndef(*module, *constants, uavPtrType);
    if (!tablePointerValue || !uavPointerValue)
    {
        return std::unexpected(!tablePointerValue ? tablePointerValue.error()
                                                  : uavPointerValue.error());
    }


    // Rebuild the declaration name table: the appends moved the ids above their
    // insertion point and added the four intrinsics.
    names = ReadNames(*module);
    const unsigned createDecl = FindName(names, "dx.op.createHandleFromBinding");
    const unsigned annotateDecl = FindName(names, "dx.op.annotateHandle");
    const unsigned loadDecl = FindName(names, "dx.op.bufferLoad.i32");
    const unsigned storeDecl = FindName(names, "dx.op.bufferStore.i32");
    if (createDecl == ~0u || annotateDecl == ~0u || loadDecl == ~0u || storeDecl == ~0u)
        return std::unexpected(MakeError("SR-DXIL-104", "the rewrite could not declare its intrinsics"));

    // Metadata: the two resources and the shader model the module now states.
    auto metadata = ParseMetadata(*module);
    if (!metadata)
        return std::unexpected(metadata.error());

    const unsigned resourcesId = *NamedNodeId(*metadata, "dx.resources");
    const std::vector<std::uint64_t> resourceFields = metadata->entries[resourcesId - 1].operands;
    if (resourceFields.size() < 2)
        return std::unexpected(MakeError("SR-DXIL-101", "the dx.resources node has the wrong shape"));

    const auto srvCount = resourceFields[0] == 0
                              ? 0u
                              : static_cast<unsigned>(metadata->entries[resourceFields[0] - 1].operands.size());
    const auto uavCount = resourceFields[1] == 0
                              ? 0u
                              : static_cast<unsigned>(metadata->entries[resourceFields[1] - 1].operands.size());


    const auto srvIdConstant = EnsureInteger(*module, *constants, types->int32, srvCount);
    const auto uavIdConstant = EnsureInteger(*module, *constants, types->int32, uavCount);
    const auto tableUpperConstant = EnsureInteger(*module, *constants, types->int32, 1);
    const auto tableRangeConstant = EnsureInteger(*module, *constants, types->int32,
                                                  contract.tableCapacity + 1);
    if (!srvIdConstant || !uavIdConstant || !tableUpperConstant || !tableRangeConstant)
    {
        return std::unexpected(!srvIdConstant ? srvIdConstant.error()
                               : !uavIdConstant ? uavIdConstant.error()
                               : !tableUpperConstant ? tableUpperConstant.error()
                                                     : tableRangeConstant.error());
    }

    const auto addResource = [&](unsigned id, unsigned pointerType, unsigned pointerValue,
                                 unsigned upper, bool uav) -> unsigned {
        const unsigned idValue = metadata->AddValue(types->int32, id);
        const unsigned typeValue = metadata->AddValue(pointerType, pointerValue);
        const unsigned name = metadata->AddString("");
        const unsigned space = metadata->AddValue(types->int32, need.fifteen32);
        const unsigned lowerValue = metadata->AddValue(types->int32, need.zero32);
        const unsigned upperValue = metadata->AddValue(types->int32, upper);
        const unsigned kind = metadata->AddValue(types->int32, need.ten32);
        std::vector<std::uint64_t> fields = {idValue, typeValue, name, space, lowerValue, upperValue, kind};
        if (uav)
        {
            fields.push_back(metadata->AddValue(types->int1, need.zero1));
            fields.push_back(metadata->AddValue(types->int1, need.zero1));
            fields.push_back(metadata->AddValue(types->int1, need.zero1));
        }
        else
        {
            fields.push_back(metadata->AddValue(types->int32, need.zero32));
        }
        const unsigned infoLow = metadata->AddValue(types->int32, need.zero32);
        const unsigned infoHigh = metadata->AddValue(types->int32, need.five32);
        fields.push_back(metadata->AddNode({infoLow, infoHigh}));
        return metadata->AddNode(std::move(fields));
    };

    const unsigned tableResource = addResource(*srvIdConstant, tablePtrType, *tablePointerValue,
                                               *tableUpperConstant, false);
    const unsigned uavResource = addResource(*uavIdConstant, uavPtrType, *uavPointerValue,
                                             need.uavCount32, true);

    if (resourceFields[0] == 0)
    {
        const unsigned list = metadata->AddNode({tableResource});
        metadata->SetOperand(resourcesId, 0, list);
    }
    else
    {
        metadata->AppendOperand(static_cast<unsigned>(resourceFields[0]), tableResource);
    }
    if (resourceFields[1] == 0)
    {
        const unsigned list = metadata->AddNode({uavResource});
        metadata->SetOperand(resourcesId, 1, list);
    }
    else
    {
        metadata->AppendOperand(static_cast<unsigned>(resourceFields[1]), uavResource);
    }

    const auto bump = [&](const std::string& name, std::size_t index) -> Result<void> {
        const unsigned nodeId = *NamedNodeId(*metadata, name);
        MdEntry& node = metadata->entries[nodeId - 1];
        if (index >= node.operands.size())
            return std::unexpected(MakeError("SR-DXIL-107", "a version node is short"));
        const std::uint64_t valueId = node.operands[index];
        if (valueId == 0 || valueId > metadata->entries.size() ||
            metadata->entries[valueId - 1].kind != MdKind::Value)
            return std::unexpected(MakeError("SR-DXIL-108", "a version field is not a constant"));
        metadata->SetValue(static_cast<unsigned>(valueId), need.six32);
        return {};
    };

    // The validator level a 6.6 module states.
    const auto versionLevel = EnsureInteger(*module, *constants, types->int32, 9);
    if (!versionLevel)
        return std::unexpected(versionLevel.error());
    if (const NamedMd* valver = FindNamed(*metadata, "dx.valver");
        valver != nullptr && !valver->operands.empty())
    {
        const unsigned nodeId = *NamedNodeId(*metadata, "dx.valver");
        MdEntry& node = metadata->entries[nodeId - 1];
        if (node.operands.size() >= 2 && node.operands[1] != 0 &&
            metadata->entries[node.operands[1] - 1].kind == MdKind::Value)
            metadata->SetValue(static_cast<unsigned>(node.operands[1]), *versionLevel);
    }
    if (auto status = bump("dx.version", 1); !status)
        return std::unexpected(status.error());
    if (auto status = bump("dx.shaderModel", 2); !status)
        return std::unexpected(status.error());

    // The lowering shifts the 64-bit address, which is an Int64Ops feature the
    // module has to declare in its entry point or the validator sees flags that do
    // not match the usage.
    std::uint64_t declaredFlags = 0;
    {
        const unsigned entryId = *NamedNodeId(*metadata, "dx.entryPoints");
        MdEntry& entry = metadata->entries[entryId - 1];
        if (entry.operands.size() >= 5 && entry.operands[4] != 0 &&
            entry.operands[4] <= metadata->entries.size())
        {
            MdEntry& properties = metadata->entries[entry.operands[4] - 1];
            if (properties.operands.size() >= 2 && properties.operands[1] != 0 &&
                properties.operands[1] <= metadata->entries.size())
            {
                const std::uint64_t flagsNode = properties.operands[1];
                MdEntry& flags = metadata->entries[flagsNode - 1];
                if (flags.kind == MdKind::Value)
                {
                    const auto current = constants->integerAt.find(flags.valueId);
                    if (current != constants->integerAt.end())
                    {
                        declaredFlags = current->second | 0x8000;
                        const auto updated = EnsureInteger(*module, *constants, types->int64,
                                                           declaredFlags);
                        if (!updated)
                            return std::unexpected(updated.error());
                        metadata->SetValue(static_cast<unsigned>(flagsNode), *updated);
                    }
                }
            }
        }
    }

    // ---------------------------------------------------------------- the sites

    std::vector<RewriteBlock*> bodies = FunctionBodies(*module);
    std::vector<unsigned> definedTypes;
    for (const RewriteBlock::Entry& entry : moduleBlock->entries)
    {
        if (entry.isBlock || entry.record.code != 8 || entry.record.values.size() < 3)
            continue;
        if (entry.record.values[2] == 0)
            definedTypes.push_back(static_cast<unsigned>(entry.record.values[0]));
    }

    const auto localCountOf = [&](unsigned bodyIndex) {
        unsigned local = 0;
        for (const RewriteBlock::Entry& entry : bodies[bodyIndex]->entries)
        {
            if (entry.isBlock && entry.block->id == kConstantsBlock)
            {
                for (const RewriteBlock::Entry& constant : entry.block->entries)
                {
                    if (constant.isBlock || constant.record.code == kCstSetType)
                        continue;
                    ++local;
                }
            }
        }
        return local;
    };

    const auto firstValueOf = [&](unsigned bodyIndex) -> Result<unsigned> {
        const auto base = ValueBase(*module);
        if (!base)
            return std::unexpected(base.error());
        unsigned params = 0;
        if (bodyIndex < definedTypes.size())
        {
            const auto found = types->functionParams.find(definedTypes[bodyIndex]);
            if (found != types->functionParams.end())
                params = static_cast<unsigned>(found->second.size());
        }
        return *base + params + localCountOf(bodyIndex);
    };

    // 6.6 removed dx.op.createHandle. The console module's own handles move to the
    // binding form, and the resources they name are the ones its metadata already
    // declares. A bound handle that is not a constant buffer has to be annotated
    // before a load may use it, so the original call becomes the annotation and the
    // binding call is inserted before it; every existing user then sees the annotated
    // handle under the same value id.
    {
        struct LegacyHandle
        {
            unsigned bodyIndex = 0;
            std::size_t entryIndex = 0;
            unsigned instruction = 0;
            unsigned indexId = 0;
            unsigned nonUniformId = 0;
            unsigned klass = 0;
            std::uint64_t space = 0;
            std::uint64_t lower = 0;
            std::uint64_t upper = 0;
            std::uint64_t kind = 0;
            std::uint64_t stride = 0;
            unsigned bind = 0;
            unsigned props = 0;
            bool annotate = false;
        };
        std::vector<LegacyHandle> legacy;

        const auto mdValue = [&](std::uint64_t operand) -> unsigned {
            if (operand == 0 || operand > metadata->entries.size())
                return 0;
            const MdEntry& entry = metadata->entries[operand - 1];
            return entry.kind == MdKind::Value ? entry.valueId : 0;
        };
        const std::uint64_t listIds[3] = {
            resourceFields.size() > 0 ? resourceFields[0] : 0u,
            resourceFields.size() > 1 ? resourceFields[1] : 0u,
            resourceFields.size() > 2 ? resourceFields[2] : 0u};

        const unsigned createHandleId = FindName(names, "dx.op.createHandle");
        if (createHandleId != ~0u)
        {
            // Collect first: resolving the binding appends constants, which moves
            // every id read after it.
            for (unsigned bodyIndex = 0; bodyIndex < bodies.size(); ++bodyIndex)
            {
                RewriteBlock& body = *bodies[bodyIndex];
                const auto first = firstValueOf(bodyIndex);
                if (!first)
                    return std::unexpected(first.error());
                const LocalConstants locals =
                    ScanBodyConstants(body, *first - localCountOf(bodyIndex));

                const auto literal = [&](std::uint64_t operand) -> Result<std::uint64_t> {
                    const unsigned id = mdValue(operand);
                    if (id == 0)
                        return std::unexpected(MakeError("SR-DXIL-115", "a resource field is not a constant"));
                    const auto module = constants->integerAt.find(id);
                    if (module != constants->integerAt.end())
                        return module->second;
                    const auto local = locals.integers.find(id);
                    if (local != locals.integers.end())
                        return local->second;
                    return std::unexpected(MakeError("SR-DXIL-115", "a resource field is not a constant"));
                };
                const auto integer = [&](unsigned id) -> const std::uint64_t* {
                    const auto module = constants->integerAt.find(id);
                    if (module != constants->integerAt.end())
                        return &module->second;
                    const auto local = locals.integers.find(id);
                    if (local != locals.integers.end())
                        return &local->second;
                    return nullptr;
                };

                unsigned instruction = 0;
                for (std::size_t index = 0; index < body.entries.size(); ++index)
                {
                    RewriteBlock::Entry& entry = body.entries[index];
                    if (entry.isBlock)
                        continue;
                    InstructionShape shape;
                    if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
                        continue;
                    if (entry.record.code == kFuncCall && entry.record.values.size() > 2)
                        shape.producesValue =
                            FunctionTypeReturnsValue(*module, static_cast<unsigned>(entry.record.values[2]));

                    if (entry.record.code == kFuncCall && entry.record.values.size() >= 9)
                    {
                        const unsigned here = *first + instruction;
                        const auto callee = static_cast<unsigned>(here - entry.record.values[3]);
                        if (callee == createHandleId)
                        {
                            LegacyHandle descriptor;
                            descriptor.bodyIndex = bodyIndex;
                            descriptor.entryIndex = index;
                            descriptor.instruction = instruction;
                            descriptor.indexId = here - static_cast<unsigned>(entry.record.values[7]);
                            descriptor.nonUniformId = here - static_cast<unsigned>(entry.record.values[8]);

                            const std::uint64_t* classValue =
                                integer(here - static_cast<unsigned>(entry.record.values[5]));
                            const std::uint64_t* rangeValue =
                                integer(here - static_cast<unsigned>(entry.record.values[6]));
                            if (classValue == nullptr || rangeValue == nullptr || *classValue > 2)
                                return std::unexpected(MakeError("SR-DXIL-116", "a console handle has no class"));

                            const unsigned list = static_cast<unsigned>(listIds[*classValue]);
                            if (list == 0)
                                return std::unexpected(MakeError("SR-DXIL-117", "a console handle names no resource list"));
                            const std::vector<std::uint64_t>& resources = metadata->entries[list - 1].operands;
                            if (*rangeValue >= resources.size())
                                return std::unexpected(MakeError("SR-DXIL-118", "a console handle is out of range"));

                            const MdEntry& resource = metadata->entries[resources[*rangeValue] - 1];
                            if (resource.operands.size() < 7)
                                return std::unexpected(MakeError("SR-DXIL-119", "a resource node is short"));

                            const auto space = literal(resource.operands[3]);
                            const auto lower = literal(resource.operands[4]);
                            const auto upper = literal(resource.operands[5]);
                            const auto kind = literal(resource.operands[6]);
                            if (!space || !lower || !upper || !kind)
                                return std::unexpected(MakeError("SR-DXIL-120", "a resource field is not a constant"));

                            descriptor.klass = *classValue;
                            descriptor.space = *space;
                            descriptor.lower = *lower;
                            descriptor.upper = *upper;
                            descriptor.kind = *kind;
                            if (*kind == 12)
                            {
                                const std::uint64_t info = resource.operands.back();
                                if (info != 0 && info <= metadata->entries.size() &&
                                    metadata->entries[info - 1].operands.size() >= 2)
                                {
                                    const auto stride = literal(metadata->entries[info - 1].operands[1]);
                                    if (stride)
                                        descriptor.stride = *stride;
                                }
                            }
                            descriptor.annotate = true;
                            legacy.push_back(std::move(descriptor));
                        }
                    }
                    instruction += shape.producesValue ? 1 : 0;
                }
            }

            // Resolve the constants and the two structs each handle names.
            for (LegacyHandle& descriptor : legacy)
            {
                const Result<unsigned> space = constant(types->int32, descriptor.space);
                const Result<unsigned> lower = constant(types->int32, descriptor.lower);
                const Result<unsigned> upper = constant(
                    types->int32, descriptor.upper > descriptor.lower ? descriptor.upper - 1
                                                                      : descriptor.lower);
                const Result<unsigned> klass = constant(types->int8, descriptor.klass);
                if (!space || !lower || !upper || !klass)
                    return std::unexpected(MakeError("SR-DXIL-121", "a binding constant is missing"));

                const auto bind = EnsureAggregate(*module, *constants, resBindType,
                                                  {*lower, *upper, *space, *klass});
                if (!bind)
                    return std::unexpected(bind.error());
                descriptor.bind = *bind;

                if (!descriptor.annotate)
                    continue;

                std::uint64_t word0 = descriptor.kind;
                std::uint64_t word1 = descriptor.stride;
                if (descriptor.kind == 4)
                {
                    // The metadata names a constant buffer 4; the annotation names it
                    // 13 and carries the register file's size, which the console
                    // module does not state.
                    word0 = 13;
                    word1 = 16;
                }
                else if (descriptor.kind == 10)
                {
                    if (descriptor.klass == 1)
                        word0 |= 0x1000;
                    word1 = 261; // R32_UINT
                }
                else if (descriptor.kind == 11)
                {
                    if (descriptor.klass == 1)
                        word0 |= 0x1000;
                    word1 = 0;
                }
                else if (descriptor.kind == 12)
                {
                    if (descriptor.klass == 1)
                        word0 |= 0x1000;
                }
                else
                {
                    return std::unexpected(MakeError("SR-DXIL-122", "a console resource kind has no annotation"));
                }

                const Result<unsigned> first = constant(types->int32, word0);
                const Result<unsigned> second = constant(types->int32, word1);
                if (!first || !second)
                    return std::unexpected(MakeError("SR-DXIL-123", "a property constant is missing"));
                const auto props = EnsureAggregate(*module, *constants, propsType, {*first, *second});
                if (!props)
                    return std::unexpected(props.error());
                descriptor.props = *props;
            }

            for (auto descriptor = legacy.rbegin(); descriptor != legacy.rend(); ++descriptor)
            {
                const auto first = firstValueOf(descriptor->bodyIndex);
                if (!first)
                    return std::unexpected(first.error());
                const unsigned callId = *first + descriptor->instruction;

                // The binding constants were appended after the descriptor was
                // collected, so a body-local argument moved; read the record's current
                // distances rather than the ids captured then.
                RewriteBlock::Entry& original =
                    bodies[descriptor->bodyIndex]->entries[descriptor->entryIndex];
                const unsigned indexId = callId - static_cast<unsigned>(original.record.values[7]);
                const unsigned nonUniformId =
                    callId - static_cast<unsigned>(original.record.values[8]);

                if (!descriptor->annotate)
                {
                    RewriteBlock::Entry& call =
                        bodies[descriptor->bodyIndex]->entries[descriptor->entryIndex];
                    call.record.code = kFuncCall;
                    call.record.values = {
                        0,
                        kExplicitFunctionType,
                        *createType,
                        static_cast<std::uint64_t>(callId - createDecl),
                        static_cast<std::uint64_t>(callId - *opCreate),
                        static_cast<std::uint64_t>(callId - descriptor->bind),
                        static_cast<std::uint64_t>(callId - indexId),
                        static_cast<std::uint64_t>(callId - nonUniformId)};
                    continue;
                }

                Emitter emitter;
                emitter.next = callId;
                const unsigned handle = emitter.Call(
                    *createType, createDecl,
                    {*opCreate, descriptor->bind, indexId, nonUniformId},
                    true);
                if (auto inserted = InsertInstructions(*module, descriptor->bodyIndex,
                                                       descriptor->instruction, emitter.records, *first);
                    !inserted)
                    return std::unexpected(inserted.error());

                const unsigned finalId = callId + 1;
                RewriteBlock::Entry& call =
                    bodies[descriptor->bodyIndex]->entries[descriptor->entryIndex + emitter.records.size()];
                call.record.code = kFuncCall;
                call.record.values = {
                    0,
                    kExplicitFunctionType,
                    *annotateType,
                    static_cast<std::uint64_t>(finalId - annotateDecl),
                    static_cast<std::uint64_t>(finalId - *opAnnotate),
                    static_cast<std::uint64_t>(finalId - handle),
                    static_cast<std::uint64_t>(finalId - descriptor->props)};
            }
        }
    }


    const auto base = ValueBase(*module);
    if (!base)
        return std::unexpected(base.error());

    std::vector<BodyWork> work;
    for (unsigned bodyIndex = 0; bodyIndex < bodies.size(); ++bodyIndex)
    {
        RewriteBlock* body = bodies[bodyIndex];
        unsigned params = 0;
        if (bodyIndex < definedTypes.size())
        {
            const auto found = types->functionParams.find(definedTypes[bodyIndex]);
            if (found != types->functionParams.end())
                params = static_cast<unsigned>(found->second.size());
        }

        unsigned localValues = 0;
        for (const RewriteBlock::Entry& entry : body->entries)
        {
            if (entry.isBlock && entry.block->id == kConstantsBlock)
            {
                for (const RewriteBlock::Entry& constant : entry.block->entries)
                {
                    if (constant.isBlock || constant.record.code == kCstSetType)
                        continue;
                    ++localValues;
                }
            }
        }

        BodyWork bodyWork;
        bodyWork.bodyIndex = bodyIndex;
        bodyWork.firstValue = *base + params + localValues;
        const LocalConstants locals =
            ScanBodyConstants(*body, bodyWork.firstValue - localValues);

        std::vector<unsigned> valueId(body->entries.size(), 0);
        std::map<unsigned, std::size_t> entryOf;
        std::vector<std::size_t> siteEntry;

        unsigned instruction = 0;
        for (std::size_t index = 0; index < body->entries.size(); ++index)
        {
            RewriteBlock::Entry& entry = body->entries[index];
            if (entry.isBlock)
                continue;

            InstructionShape shape;
            if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
                return std::unexpected(MakeError("SR-DXIL-096", "the rewrite cannot decode a function-body record"));
            if (entry.record.code == kFuncCall && entry.record.values.size() > 2)
                shape.producesValue =
                    FunctionTypeReturnsValue(*module, static_cast<unsigned>(entry.record.values[2]));

            const unsigned id = bodyWork.firstValue + instruction;
            valueId[index] = id;
            if (shape.producesValue)
                entryOf[id] = index;

            if (entry.record.code == kFuncCall && entry.record.values.size() >= 6)
            {
                const auto callee = static_cast<unsigned>(id - entry.record.values[3]);
                const std::string text = names.count(callee) != 0 ? names[callee] : std::string();
                const bool load = text.rfind("xbox.global_load_", 0) == 0;
                const bool store = text.rfind("xbox.global_store_", 0) == 0;
                if (load || store)
                {
                    Site site;
                    site.entryIndex = index;
                    site.instruction = instruction;
                    site.store = store;
                    site.vaAbsolute = id - static_cast<unsigned>(entry.record.values[5]);
                    if (store)
                    {
                        if (entry.record.values.size() < 7)
                            return std::unexpected(MakeError("SR-DXIL-097", "a console store call has the wrong shape"));
                        site.valueAbsolute = id - static_cast<unsigned>(entry.record.values[6]);
                    }
                    site.components = text.find("dwordx4") != std::string::npos ? 4
                                      : text.find("dwordx3") != std::string::npos ? 3
                                      : text.find("dwordx2") != std::string::npos ? 2
                                                                                 : 1;
                    bodyWork.sites.push_back(site);
                }
            }
            instruction += shape.producesValue ? 1 : 0;
        }

        if (bodyWork.sites.empty())
            continue;

        // A load's result may only be read component-wise. A store's value may only
        // be a chain of insertvalue (flattened below) or a constant.
        for (std::size_t index = 0; index < body->entries.size(); ++index)
        {
            const RewriteBlock::Entry& entry = body->entries[index];
            if (entry.isBlock)
                continue;
            InstructionShape shape;
            if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
                continue;
            if (entry.record.code == kFuncCall && entry.record.values.size() > 2)
                shape.producesValue =
                    FunctionTypeReturnsValue(*module, static_cast<unsigned>(entry.record.values[2]));

            for (unsigned position = 0; position < entry.record.values.size(); ++position)
            {
                const bool explicitValue =
                    std::find(shape.valueOperands.begin(), shape.valueOperands.end(), position) !=
                    shape.valueOperands.end();
                if (!explicitValue && position < shape.trailingValuesFrom)
                    continue;
                if (std::find(shape.signedValueOperands.begin(), shape.signedValueOperands.end(),
                              position) != shape.signedValueOperands.end())
                    continue;
                const auto target = static_cast<unsigned>(
                    valueId[index] - entry.record.values[position]);
                for (Site& site : bodyWork.sites)
                {
                    if (site.store || target != site.instruction + bodyWork.firstValue)
                        continue;
                    if (entry.record.code != kFuncExtractVal || position != 0 ||
                        entry.record.values.size() < 2)
                    {
                        return std::unexpected(MakeError(
                            "SR-DXIL-112",
                            "a console load result is used as a value, not read with extractvalue"));
                    }
                    ExtractUse use;
                    use.entryIndex = index;
                    use.instruction = static_cast<unsigned>(valueId[index] - bodyWork.firstValue);
                    use.component = static_cast<unsigned>(entry.record.values[1]);
                    site.uses.push_back(use);
                }
            }
        }

        // Flatten each store's value: follow insertvalue operands to the scalars they
        // insert, ending at an aggregate constant or undef.
        for (Site& site : bodyWork.sites)
        {
            if (!site.store)
                continue;
            if (site.components == 1)
            {
                // A dword store takes the scalar itself, not an aggregate.
                site.valueComponents[0] = site.valueAbsolute;
                continue;
            }
            unsigned current = site.valueAbsolute;
            for (unsigned depth = 0; depth < 16 && current != 0; ++depth)
            {
                const auto instructionEntry = entryOf.find(current);
                if (instructionEntry != entryOf.end())
                {
                    RewriteBlock::Entry& entry = body->entries[instructionEntry->second];
                    if (entry.record.code != kFuncInsertVal || entry.record.values.size() < 3)
                        return std::unexpected(MakeError(
                            "SR-DXIL-113", "a console store value is not an insertvalue chain"));
                    const unsigned here = current;
                    const unsigned element = here - static_cast<unsigned>(entry.record.values[1]);
                    const unsigned aggregate = here - static_cast<unsigned>(entry.record.values[0]);
                    const unsigned component = static_cast<unsigned>(entry.record.values[2]);
                    if (component < 4)
                        site.valueComponents[component] = element;
                    site.chain.emplace_back(instructionEntry->second, element);
                    current = aggregate;
                    continue;
                }
                const std::vector<std::uint64_t>* aggregate = nullptr;
                const auto moduleAggregate = constants->aggregates.find(current);
                if (moduleAggregate != constants->aggregates.end())
                    aggregate = &moduleAggregate->second;
                const auto localAggregate = locals.aggregates.find(current);
                if (aggregate == nullptr && localAggregate != locals.aggregates.end())
                    aggregate = &localAggregate->second;
                if (aggregate != nullptr)
                {
                    for (unsigned component = 0;
                         component < 4 && component < aggregate->size(); ++component)
                    {
                        const unsigned element = static_cast<unsigned>((*aggregate)[component]);
                        // A store may not assign an undefined value to a UAV, so an
                        // undefined component becomes a defined zero.
                        bool undefined = locals.undefs.count(element) != 0;
                        for (const auto& [type, id] : constants->undefs)
                        {
                            (void)type;
                            if (id == element)
                                undefined = true;
                        }
                        if (!undefined)
                            site.valueComponents[component] = element;
                    }
                    break;
                }
                bool undef = false;
                for (const auto& [type, id] : constants->undefs)
                {
                    (void)type;
                    if (id == current)
                        undef = true;
                }
                if (locals.undefs.count(current) != 0)
                    undef = true;
                if (!undef)
                    return std::unexpected(MakeError(
                        "SR-DXIL-114", "a console store value is neither a chain nor a constant"));
                break;
            }
        }

        work.push_back(std::move(bodyWork));
    }

    if (work.empty())
        return std::unexpected(MakeError("SR-DXIL-098", "the module declares console memory but never calls it"));

    const unsigned i32 = types->int32;

    for (BodyWork& body : work)
    {
        // Later sites first: an insertion only moves the values after it, so the
        // sites that still have to run keep their entry index and value ids.
        for (auto site = body.sites.rbegin(); site != body.sites.rend(); ++site)
        {
            const unsigned callId = body.firstValue + site->instruction;
            Emitter emitter;
            emitter.next = callId;

            const unsigned vaLo = emitter.Truncate(site->vaAbsolute, i32);
            const unsigned vaHi = emitter.Truncate(
                emitter.Binary(site->vaAbsolute, need.nine64, kBinLShr), i32);

            const unsigned tableHandle =
                emitter.Call(*createType, createDecl, {*opCreate, *tableBind, need.zero32, need.zero1}, true);
            const unsigned tableAnnotated =
                emitter.Call(*annotateType, annotateDecl, {*opAnnotate, tableHandle, *tableProps}, true);
            const unsigned header =
                emitter.Call(*loadType, loadDecl, {*opLoad, tableAnnotated, need.zero32, *undefI32}, true);
            const unsigned count = emitter.Extract(header, 0);
            const unsigned capped = emitter.Select(
                emitter.Compare(count, need.uavCount32, kCmpUgt), need.uavCount32, count);

            unsigned lo = need.zero32;
            unsigned hi = capped;
            for (unsigned step = 0; step < 13; ++step)
            {
                const unsigned active = emitter.Compare(lo, hi, kCmpUlt);
                const unsigned mid = emitter.Binary(emitter.Binary(lo, hi, kBinAdd), need.one32, kBinLShr);
                const unsigned element = emitter.Binary(mid, need.one32, kBinAdd);
                const unsigned entry =
                    emitter.Call(*loadType, loadDecl, {*opLoad, tableAnnotated, element, *undefI32}, true);
                const unsigned entryLo = emitter.Extract(entry, 0);
                const unsigned entryHi = emitter.Extract(entry, 1);
                const unsigned hiLess = emitter.Compare(entryHi, vaHi, kCmpUlt);
                const unsigned hiEqual = emitter.Compare(entryHi, vaHi, kCmpEq);
                const unsigned loLess = emitter.Compare(entryLo, vaLo, kCmpUle);
                const unsigned both = emitter.Binary(hiEqual, loLess, kBinAnd);
                const unsigned before = emitter.Binary(hiLess, both, kBinOr);
                const unsigned take = emitter.Binary(active, before, kBinAnd);
                const unsigned nextHi = emitter.Select(active, mid, hi);
                lo = emitter.Select(take, element, lo);
                hi = emitter.Select(take, hi, nextHi);
            }

            const unsigned entry =
                emitter.Call(*loadType, loadDecl, {*opLoad, tableAnnotated, lo, *undefI32}, true);
            const unsigned entryLo = emitter.Extract(entry, 0);
            const unsigned entryHi = emitter.Extract(entry, 1);
            const unsigned entrySize = emitter.Extract(entry, 2);
            const unsigned entrySlot = emitter.Extract(entry, 3);

            const unsigned present = emitter.Compare(lo, need.zero32, kCmpNe);
            const unsigned deltaLo = emitter.Binary(vaLo, entryLo, kBinSub);
            const unsigned borrow = emitter.Compare(vaLo, entryLo, kCmpUlt);
            const unsigned deltaHiRaw = emitter.Binary(vaHi, entryHi, kBinSub);
            const unsigned deltaHiBorrow = emitter.Binary(deltaHiRaw, need.one32, kBinSub);
            const unsigned deltaHi = emitter.Select(borrow, deltaHiBorrow, deltaHiRaw);
            const unsigned highZero = emitter.Compare(deltaHi, need.zero32, kCmpEq);
            const unsigned inside = emitter.Compare(deltaLo, entrySize, kCmpUlt);
            const unsigned covered =
                emitter.Binary(emitter.Binary(present, highZero, kBinAnd), inside, kBinAnd);
            const unsigned dword = emitter.Binary(deltaLo, need.two32, kBinLShr);
            const unsigned slot = emitter.Select(covered, entrySlot, need.zero32);

            const unsigned uavHandle =
                emitter.Call(*createType, createDecl, {*opCreate, *uavBind, slot, need.one1}, true);
            const unsigned uavAnnotated =
                emitter.Call(*annotateType, annotateDecl, {*opAnnotate, uavHandle, *uavProps}, true);

            // One poisoned index per component: a miss reads zero and drops the write.
            const auto componentIndex = [&](unsigned k) {
                const unsigned shifted = emitter.Binary(
                    dword, k == 0 ? need.zero32 : k == 1 ? need.one32 : k == 2 ? need.two32 : need.three32,
                    kBinAdd);
                return emitter.Select(covered, shifted, need.max32);
            };

            std::vector<unsigned> components;
            for (unsigned k = 0; k < site->components; ++k)
            {
                if (site->store)
                {
                    components.push_back(site->valueComponents[k] != 0 ? site->valueComponents[k]
                                                                       : need.zero32);
                    continue;
                }
                const unsigned loaded =
                    emitter.Call(*loadType, loadDecl,
                                 {*opLoad, uavAnnotated, componentIndex(k), *undefI32}, true);
                components.push_back(emitter.Extract(loaded, 0));
            }

            if (site->store)
            {
                for (unsigned k = 0; k + 1 < site->components; ++k)
                {
                    const unsigned value = components[k];
                    emitter.Call(*storeType, storeDecl,
                                 {*opStore, uavAnnotated, componentIndex(k), *undefI32, value, value,
                                  value, value, need.fifteen8},
                                 false);
                }
                const unsigned value = components.back();
                const unsigned index = componentIndex(site->components - 1);
                const unsigned finalId = emitter.next;
                std::vector<std::uint64_t> finalValues = {
                    0,
                    kExplicitFunctionType,
                    *storeType,
                    static_cast<std::uint64_t>(finalId - storeDecl),
                    static_cast<std::uint64_t>(finalId - *opStore),
                    static_cast<std::uint64_t>(finalId - uavAnnotated),
                    static_cast<std::uint64_t>(finalId - index),
                    static_cast<std::uint64_t>(finalId - *undefI32),
                    static_cast<std::uint64_t>(finalId - value),
                    static_cast<std::uint64_t>(finalId - value),
                    static_cast<std::uint64_t>(finalId - value),
                    static_cast<std::uint64_t>(finalId - value),
                    static_cast<std::uint64_t>(finalId - need.fifteen8)};

                if (auto inserted = InsertInstructions(*module, body.bodyIndex, site->instruction,
                                                       emitter.records, body.firstValue);
                    !inserted)
                    return std::unexpected(inserted.error());
                RewriteBlock::Entry& call =
                    bodies[body.bodyIndex]->entries[site->entryIndex + emitter.records.size()];
                call.record.code = kFuncCall;
                call.record.values = std::move(finalValues);

                // The insertvalue chain no longer builds a struct; each link becomes
                // the scalar it inserted, so the validator sees no structure literal.
                for (const auto& [entryIndex, scalar] : site->chain)
                {
                    RewriteBlock::Entry& link = bodies[body.bodyIndex]->entries[entryIndex];
                    const unsigned id = ValueIdAt(*module, *bodies[body.bodyIndex], body.firstValue, entryIndex);
                    link.record.code = kFuncBinop;
                    link.record.values = {static_cast<std::uint64_t>(id - scalar),
                                          static_cast<std::uint64_t>(id - need.zero32), kBinAdd};
                }
            }
            else
            {
                const unsigned finalId = emitter.next;
                const std::vector<std::uint64_t> finalValues = {
                    static_cast<std::uint64_t>(finalId - components.front()),
                    static_cast<std::uint64_t>(finalId - need.zero32),
                    kBinAdd};

                if (auto inserted = InsertInstructions(*module, body.bodyIndex, site->instruction,
                                                       emitter.records, body.firstValue);
                    !inserted)
                    return std::unexpected(inserted.error());
                RewriteBlock::Entry& call =
                    bodies[body.bodyIndex]->entries[site->entryIndex + emitter.records.size()];
                call.record.code = kFuncBinop;
                call.record.values = finalValues;

                // Every extractvalue of the console call becomes the component it
                // asked for; the aggregate never exists.
                for (const ExtractUse& use : site->uses)
                {
                    const std::size_t entryIndex = use.entryIndex + emitter.records.size();
                    const unsigned id = ValueIdAt(*module, *bodies[body.bodyIndex], body.firstValue, entryIndex);
                    const unsigned component =
                        use.component < components.size() ? components[use.component] : *undefI32;
                    RewriteBlock::Entry& extract = bodies[body.bodyIndex]->entries[entryIndex];
                    extract.record.code = kFuncBinop;
                    extract.record.values = {static_cast<std::uint64_t>(id - component),
                                             static_cast<std::uint64_t>(id - need.zero32), kBinAdd};
                }
            }
        }
    }

    // The console declarations have no callers left and DXIL does not define them.
    std::sort(consoleFunctions.begin(), consoleFunctions.end(), std::greater<unsigned>());
    for (const unsigned id : consoleFunctions)
    {
        const auto removed = RemoveFunctionDeclaration(*module, id);
        if (!removed)
            return std::unexpected(removed.error());
    }

    // The validator refuses an intrinsic that is declared and never called, and this
    // pass retires the legacy createHandle and may leave bufferStore unused.
    names = ReadNames(*module);
    std::set<unsigned> used;
    for (unsigned bodyIndex = 0; bodyIndex < bodies.size(); ++bodyIndex)
    {
        const auto first = firstValueOf(bodyIndex);
        if (!first)
            return std::unexpected(first.error());
        unsigned instruction = 0;
        for (const RewriteBlock::Entry& entry : bodies[bodyIndex]->entries)
        {
            if (entry.isBlock)
                continue;
            InstructionShape shape;
            if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
                continue;
            if (entry.record.code == kFuncCall && entry.record.values.size() > 2)
                shape.producesValue =
                    FunctionTypeReturnsValue(*module, static_cast<unsigned>(entry.record.values[2]));
            if (entry.record.code == kFuncCall && entry.record.values.size() >= 4)
            {
                const unsigned here = *first + instruction;
                used.insert(static_cast<unsigned>(here - entry.record.values[3]));
            }
            instruction += shape.producesValue ? 1 : 0;
        }
    }

    std::vector<unsigned> unused;
    for (const auto& [id, name] : names)
    {
        if (name.rfind("dx.op.", 0) == 0 && used.count(id) == 0)
            unused.push_back(id);
    }
    std::sort(unused.begin(), unused.end(), std::greater<unsigned>());
    for (const unsigned id : unused)
    {
        const auto removed = RemoveFunctionDeclaration(*module, id);
        if (!removed)
            return std::unexpected(removed.error());
    }

    const auto psv = AddPsvResources(psv0, contract);
    if (!psv)
        return std::unexpected(psv.error());

    const auto written = WriteBitstream(*module);
    if (!written)
        return std::unexpected(written.error());

    VaBindingResult result;
    result.bitcode = *written;
    result.psv0 = std::move(*psv);
    // 64 UAV slots (the range the table indexes) and Int64Ops (the address shift),
    // which is what the entry point's Int64 flag maps to in the container's part.
    result.featureFlags = 0x8008;
    result.bumpedShaderModel = true;
    result.changed = true;
    return result;
}

} // namespace SR::Backend::DXIL
