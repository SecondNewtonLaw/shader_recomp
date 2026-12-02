#include "SR/Backend/DXIL/Rewrite.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <limits>
#include <utility>

#include "BitcodeReader.hpp"
#include "Bitstream.hpp"

// The rewriter keeps the bitstream's own structure: blocks, records and the order
// they appear in. That matters because a module's value numbering is implied by the
// order of its records, not stated anywhere, so the only safe way to move a value is
// to re-emit the records around it with their references shifted.

namespace SR::Backend::DXIL {
namespace {

std::int64_t DecodeSigned(std::uint64_t value);
std::uint64_t EncodeSigned(std::int64_t value);

Diagnostic MakeError(std::string code, std::string message)
{
    return Diagnostic::Error(std::move(code), std::move(message), 0);
}

// Module block codes, from LLVMBitCodes.h.
enum : unsigned
{
    kModuleBlock = 8,
    kFunctionBlock = 12,
    kConstantsBlock = 11,
    kModuleCodeGlobalVar = 7,
    kModuleCodeFunction = 8,
    kCstSetType = 1,
};

// Function-body codes.
enum : unsigned
{
    kFuncBinop = 2,
    kFuncCast = 3,
    kFuncRet = 10,
    kFuncBr = 11,
    kFuncUnreachable = 15,
    kFuncPhi = 16,
    kFuncAlloca = 19,
    kFuncLoad = 20,
    kFuncCmp2 = 28,
    kFuncVSelect = 29,
    kFuncExtractElt = 6,
    kFuncInsertElt = 7,
    kFuncExtractVal = 26,
    kFuncInsertVal = 27,
    kFuncCall = 34,
    kFuncSelect = 36,
    kFuncGep = 43,
    kFuncStore = 44,
};

} // namespace

bool DescribeInstruction(unsigned code, InstructionShape& shape)
{
    shape = InstructionShape{};
    switch (code)
    {
    case 1: // FUNC_CODE_DECLAREBLOCKS: [n x block count], not an instruction
        shape.producesValue = false;
        return true;
    case kFuncBinop:
        // BINOP: [opval, opval, opcode]
        shape.valueOperands = {0, 1};
        shape.producesValue = true;
        return true;
    case kFuncCast:
        // CAST: [opval, opty, destty, opcode]
        shape.valueOperands = {0};
        shape.producesValue = true;
        return true;
    case kFuncRet:
        // RET: [] or [opty, opval]
        if (shape.valueOperands.empty())
            shape.valueOperands = {};
        shape.producesValue = false;
        return true;
    case kFuncBr:
        // BR: [bb#] or [bb#, bb#, opval]
        shape.producesValue = false;
        return true;
    case kFuncUnreachable:
        shape.producesValue = false;
        return true;
    case kFuncPhi:
        shape.producesValue = true;
        return true;
    case kFuncExtractElt:
        // EXTRACTELT: [vec, index], each a value reference
        shape.valueOperands = {0, 1};
        shape.producesValue = true;
        return true;
    case kFuncInsertElt:
        // INSERTELT: [vec, element, index]
        shape.valueOperands = {0, 1, 2};
        shape.producesValue = true;
        return true;
    case kFuncAlloca:
        // ALLOCA: [instty, opty, op, align], where op is an *absolute* value id
        // (getFnValueByID reads it directly), so it is not renumbered and not
        // relative to the instruction.
        shape.valueOperands = {};
        shape.producesValue = true;
        return true;
    case kFuncLoad:
        // LOAD: [opty, op, align, vol]
        shape.valueOperands = {0};
        shape.producesValue = true;
        return true;
    case kFuncCmp2:
        // CMP2: [opval, opval, pred]
        shape.valueOperands = {0, 1};
        shape.producesValue = true;
        return true;
    case kFuncVSelect:
    case kFuncSelect:
        // SELECT: [ty, opval, opval, opval]
        shape.valueOperands = {1, 2, 3};
        shape.producesValue = true;
        return true;
    case kFuncExtractVal:
        // EXTRACTVAL: [opval, n x index]
        shape.valueOperands = {0};
        shape.producesValue = true;
        return true;
    case kFuncInsertVal:
        // INSERTVAL: [opval, opval, n x index]
        shape.valueOperands = {0, 1};
        shape.producesValue = true;
        return true;
    case kFuncGep:
        // GEP: [inbounds, sourceType, opval, opval, ...]
        shape.valueOperands = {2, 3};
        shape.producesValue = true;
        return true;
    case kFuncCall:
        // CALL: [attr, cc, fnty, opval, arg...] - the callee and every argument are
        // value references, and an argument is encoded like one (relative to the
        // call). Missing the arguments leaves them pointing one value short after an
        // insertion, which the reader reports only as "Invalid record".
        shape.valueOperands = {3};
        shape.trailingValuesFrom = 4;
        shape.producesValue = true; // corrected by the caller from the callee's type
        return true;
    case kFuncStore:
        // STORE: [opval, opval, align, vol]
        shape.valueOperands = {0, 1};
        shape.producesValue = false;
        return true;
    default:
        return false;
    }
}

bool DescribeInstruction(unsigned code, const std::vector<std::uint64_t>& values,
                         InstructionShape& shape)
{
    if (!DescribeInstruction(code, shape))
        return false;

    switch (code)
    {
    case 6:  // EXTRACTELEMENT: [vec, index] - both references
    case 7:  // INSERTELEMENT: [vec, element, index]
        break;
    case 10: // RET: [] or [opty, opval]
        shape.valueOperands = values.size() == 2 ? std::vector<unsigned>{1} : std::vector<unsigned>{};
        break;
    case 11: // BR: [bb] or [bb, bb, cond]
        shape.valueOperands = values.size() == 3 ? std::vector<unsigned>{2} : std::vector<unsigned>{};
        break;
    case 13: // INVOKE: [attr, cc, fnty, fnid, args..., bb1, bb2]
        shape.valueOperands = {3};
        shape.trailingValuesFrom = 4;
        break;
    case 16: // PHI: [ty, (sign-rotated distance, bb#) x n]
        shape.signedValueOperands.clear();
        for (unsigned index = 1; index < values.size(); index += 2)
            shape.signedValueOperands.push_back(index);
        break;
    case 19: // ALLOCA: [instty, opty, absolute id, align]
        shape.absoluteOperands = {2};
        break;
    case 20: // LOAD: [opty, op, align, vol]
        shape.valueOperands = {1};
        break;
    case 27: // INSERTVAL: [opval, opval, n x index]
        shape.valueOperands = {0, 1};
        break;
    case 43: // GEP: [inbounds, sourceType, opval, indices...]
        shape.valueOperands = {2};
        for (unsigned index = 3; index < values.size(); ++index)
            shape.valueOperands.push_back(index);
        break;
    case 8: // SHUFFLEVECTOR: [v1, v2, mask]
        shape.valueOperands = {0, 1, 2};
        break;
    case 29: // select: [true, false, condition]; a vector form adds the types
        if (values.size() == 3)
            shape.valueOperands = {0, 1, 2};
        else if (values.size() == 4)
            shape.valueOperands = {1, 2, 3};
        else if (values.size() == 5)
            shape.valueOperands = {1, 2, 4};
        break;
    case 36: // the obsolete select form: [true, false, condition]
        shape.valueOperands = {0, 1, 2};
        break;
    default:
        break;
    }
    return true;
}

namespace {

// Reads the whole stream into blocks. The reader hands items back depth first, so a
// stack of blocks is enough to place each entry.
Result<RewriteModule> Build(std::span<const std::uint8_t> bitcode)
{
    BitcodeReader reader(bitcode);
    if (!reader.Start())
        return std::unexpected(MakeError("SR-DXIL-050", "the module is not an LLVM bitstream"));

    RewriteModule module;
    module.root.id = 0;
    module.root.codeSize = 2;

    std::vector<RewriteBlock*> stack{&module.root};
    for (;;)
    {
        const BitcodeItem item = reader.Next();
        switch (item.event)
        {
        case BitcodeEvent::End:
            if (stack.size() != 1)
                return std::unexpected(MakeError("SR-DXIL-051", "the bitstream ends inside a block"));
            return module;
        case BitcodeEvent::Problem:
            return std::unexpected(MakeError("SR-DXIL-052", item.problem));
        case BitcodeEvent::EnterBlock:
        {
            RewriteBlock& parent = *stack.back();
            parent.entries.push_back(RewriteBlock::Entry{});
            RewriteBlock::Entry& entry = parent.entries.back();
            entry.isBlock = true;
            entry.block = std::make_unique<RewriteBlock>();
            entry.block->id = item.blockId;
            entry.block->codeSize = item.codeSize;
            stack.push_back(entry.block.get());
            break;
        }
        case BitcodeEvent::ExitBlock:
            if (stack.size() < 2)
                return std::unexpected(MakeError("SR-DXIL-053", "a block ends that never started"));
            stack.pop_back();
            break;
        case BitcodeEvent::Record:
        {
            RewriteBlock& block = *stack.back();
            RewriteBlock::Entry entry;
            entry.isBlock = false;
            entry.record.code = item.code;
            entry.record.values = item.values;
            block.entries.push_back(std::move(entry));
            break;
        }
        }
    }
}

void Emit(const RewriteBlock& block, Bitstream& out)
{
    for (const RewriteBlock::Entry& entry : block.entries)
    {
        if (entry.isBlock)
        {
            out.EnterBlock(entry.block->id, entry.block->codeSize);
            Emit(*entry.block, out);
            out.EndBlock();
        }
        else
        {
            out.Record(entry.record.code, entry.record.values);
        }
    }
}

} // namespace

Result<RewriteModule> ReadBitstream(std::span<const std::uint8_t> bitcode) { return Build(bitcode); }

Result<std::vector<std::uint8_t>> WriteBitstream(const RewriteModule& module)
{
    Bitstream out;
    Emit(module.root, out);
    return out.Take();
}

Result<std::vector<std::uint8_t>> RoundTripBitcode(std::span<const std::uint8_t> bitcode)
{
    auto module = Build(bitcode);
    if (!module)
        return std::unexpected(module.error());
    return WriteBitstream(*module);
}

Result<unsigned> ValueBase(const RewriteModule& module)
{
    const RewriteBlock* block = nullptr;
    for (const RewriteBlock::Entry& entry : module.root.entries)
    {
        if (entry.isBlock && entry.block->id == kModuleBlock)
            block = entry.block.get();
    }
    if (block == nullptr)
        return std::unexpected(MakeError("SR-DXIL-054", "the bitstream has no module block"));

    unsigned count = 0;
    for (const RewriteBlock::Entry& entry : block->entries)
    {
        if (entry.isBlock && entry.block->id == kConstantsBlock)
        {
            for (const RewriteBlock::Entry& constant : entry.block->entries)
            {
                if (!constant.isBlock && constant.record.code != kCstSetType)
                    ++count;
            }
            continue;
        }
        if (entry.isBlock)
            continue;
        if (entry.record.code == kModuleCodeGlobalVar || entry.record.code == kModuleCodeFunction)
            ++count;
    }
    return count;
}

std::vector<RewriteBlock*> FunctionBodies(RewriteModule& module)
{
    std::vector<RewriteBlock*> bodies;
    for (RewriteBlock::Entry& entry : module.root.entries)
    {
        if (!entry.isBlock || entry.block->id != kModuleBlock)
            continue;
        for (RewriteBlock::Entry& item : entry.block->entries)
        {
            if (item.isBlock && item.block->id == kFunctionBlock)
                bodies.push_back(item.block.get());
        }
    }
    return bodies;
}

Result<void> InsertInstructions(RewriteModule& module, unsigned bodyIndex, unsigned afterInstruction,
                                const std::vector<InsertedRecord>& records, unsigned valueBase)
{
    unsigned baseValue = 0;
    if (valueBase != 0)
    {
        baseValue = valueBase;
    }
    else
    {
        auto base = ValueBase(module);
        if (!base)
            return std::unexpected(base.error());
        baseValue = *base;
    }

    std::vector<RewriteBlock*> bodies = FunctionBodies(module);
    if (bodyIndex >= bodies.size())
        return std::unexpected(MakeError("SR-DXIL-057", "the function body does not exist"));
    RewriteBlock& body = *bodies[bodyIndex];

    unsigned insertedValues = 0;
    for (const InsertedRecord& record : records)
        insertedValues += record.producesValue ? 1 : 0;

    // Walk the body: decode each instruction, shift the references that point before
    // the insertion point, and remember where the insertion belongs.
    std::size_t insertAt = body.entries.size();
    unsigned instruction = 0;
    bool placed = false;
    for (std::size_t index = 0; index < body.entries.size(); ++index)
    {
        RewriteBlock::Entry& entry = body.entries[index];
        if (entry.isBlock)
        {
            // A body's constants block sits before its instructions. It is not an
            // instruction, so it never carries the insertion point; a record placed
            // in front of it would land before DECLAREBLOCKS.
            continue;
        }

        InstructionShape shape;
        if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
            return std::unexpected(MakeError("SR-DXIL-056", "the rewriter cannot decode a function-body record with code " +
                                                               std::to_string(entry.record.code)));
        if (entry.record.code == 34 && entry.record.values.size() > 2)
            shape.producesValue =
                FunctionTypeReturnsValue(module, static_cast<unsigned>(entry.record.values[2]));

        if (!placed && instruction >= afterInstruction && entry.record.code != 1)
        {
            insertAt = index;
            placed = true;
        }

        if (insertedValues != 0 && instruction >= afterInstruction)
        {
            const std::uint64_t insertionId = static_cast<std::uint64_t>(baseValue) +
                                              static_cast<std::uint64_t>(afterInstruction);
            for (const unsigned position : shape.absoluteOperands)
            {
                if (position < entry.record.values.size() && entry.record.values[position] >= insertionId)
                    entry.record.values[position] += insertedValues;
            }
            for (unsigned position = 0; position < entry.record.values.size(); ++position)
            {
                const bool explicitValue =
                    std::find(shape.valueOperands.begin(), shape.valueOperands.end(), position) !=
                    shape.valueOperands.end();
                if (!explicitValue && position < shape.trailingValuesFrom)
                    continue;

                // A forward reference is stored as a wrapped 32-bit distance, so the
                // target has to be recovered in the same width.
                const std::uint64_t distance = entry.record.values[position];
                const std::int32_t target = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(instruction) - static_cast<std::uint32_t>(distance));
                if (target < static_cast<std::int32_t>(afterInstruction))
                    entry.record.values[position] = distance + insertedValues;
            }
        }

        // A phi's incoming value can sit after the insertion even when the phi is
        // before it, so its signed distance follows both ends.
        for (const unsigned position : shape.signedValueOperands)
        {
            if (position >= entry.record.values.size())
                continue;
            const std::int64_t distance = DecodeSigned(entry.record.values[position]);
            const std::int32_t target = static_cast<std::int32_t>(
                static_cast<std::uint32_t>(instruction) - static_cast<std::uint32_t>(distance));
            std::int64_t shift = 0;
            if (static_cast<std::int32_t>(instruction) >= static_cast<std::int32_t>(afterInstruction))
                shift += static_cast<std::int64_t>(insertedValues);
            if (target >= static_cast<std::int32_t>(afterInstruction))
                shift -= static_cast<std::int64_t>(insertedValues);
            if (shift != 0)
                entry.record.values[position] = EncodeSigned(distance + shift);
        }

        instruction += shape.producesValue ? 1 : 0;
    }

    // Encode the new records: an absolute value id is turned into the distance from
    // the instruction that names it, which is what the format stores.
    std::vector<RewriteBlock::Entry> encoded;
    unsigned carried = 0;
    for (const InsertedRecord& record : records)
    {
        const std::int64_t here = static_cast<std::int64_t>(baseValue) +
                                  static_cast<std::int64_t>(afterInstruction) + static_cast<std::int64_t>(carried);
        RewriteBlock::Entry entry;
        entry.isBlock = false;
        entry.record.code = record.code;
        entry.record.values = record.values;
        for (unsigned position = 0; position < entry.record.values.size(); ++position)
        {
            const bool explicitValue =
                std::find(record.valueOperands.begin(), record.valueOperands.end(), position) !=
                record.valueOperands.end();
            if (!explicitValue && position < record.trailingValuesFrom)
                continue;
            const std::int64_t target = static_cast<std::int64_t>(entry.record.values[position]);
            entry.record.values[position] = static_cast<std::uint64_t>(here - target);
        }
        carried += record.producesValue ? 1 : 0;
        encoded.push_back(std::move(entry));
    }

    body.entries.insert(body.entries.begin() + static_cast<std::ptrdiff_t>(insertAt),
                        std::make_move_iterator(encoded.begin()), std::make_move_iterator(encoded.end()));
    return {};
}

Result<std::vector<std::uint8_t>> InsertProbe(std::span<const std::uint8_t> bitcode)
{
    auto module = Build(bitcode);
    if (!module)
        return std::unexpected(module.error());

    auto base = ValueBase(*module);
    if (!base)
        return std::unexpected(base.error());

    std::vector<RewriteBlock*> bodies = FunctionBodies(*module);
    if (bodies.empty())
        return std::unexpected(MakeError("SR-DXIL-057", "the module defines no function body"));
    RewriteBlock& body = *bodies.front();

    // The first instruction that produces a value: it is the one the probe duplicates,
    // so the renumbering is exercised by every reference that follows it.
    unsigned instruction = 0;
    InstructionShape shape;
    bool found = false;
    for (const RewriteBlock::Entry& entry : body.entries)
    {
        if (entry.isBlock)
            return std::unexpected(MakeError("SR-DXIL-055", "a function body nests a block"));
        if (DescribeInstruction(entry.record.code, shape))
        {
            if (shape.producesValue)
            {
                found = true;
                break;
            }
            continue;
        }
        ++instruction;
    }
    if (!found)
        return std::unexpected(MakeError("SR-DXIL-058", "the function has no instruction to duplicate"));

    // The duplicate is the same instruction one position later, so each of its value
    // operands names the same value from one further along.
    InsertedRecord copy;
    copy.code = 0;
    copy.producesValue = true;
    unsigned index = 0;
    for (const RewriteBlock::Entry& entry : body.entries)
    {
        if (entry.isBlock)
            continue;
        InstructionShape candidate;
        if (!DescribeInstruction(entry.record.code, candidate))
            continue;
        if (candidate.producesValue)
        {
            if (index == instruction)
            {
                copy.code = entry.record.code;
                copy.values = entry.record.values;
                copy.valueOperands = candidate.valueOperands;
                copy.trailingValuesFrom = candidate.trailingValuesFrom;
            }
            ++index;
        }
    }

    // Its operands are stated as absolute ids, which is what InsertInstructions takes.
    for (unsigned position = 0; position < copy.values.size(); ++position)
    {
        const bool explicitValue =
            std::find(copy.valueOperands.begin(), copy.valueOperands.end(), position) != copy.valueOperands.end();
        if (!explicitValue && position < copy.trailingValuesFrom)
            continue;
        const std::int64_t target = static_cast<std::int64_t>(*base) + static_cast<std::int64_t>(instruction) -
                                    static_cast<std::int64_t>(copy.values[position]);
        copy.values[position] = static_cast<std::uint64_t>(target);
    }

    // Insert at the end of the value-producing instructions, which is where nothing
    // after it has to shift, so the encoding of the copy is tested on its own before
    // the renumbering is.

    const auto inserted = InsertInstructions(*module, 0, 1, {copy});
    if (!inserted)
        return std::unexpected(inserted.error());

    return WriteBitstream(*module);
}

namespace {

// The constants block's record for an integer literal; the set-type record is the
// enum's kCstSetType.
constexpr unsigned kCstInteger = 4;

unsigned RotateSign(std::int64_t value)
{
    if (value >= 0)
        return static_cast<unsigned>(value) << 1;
    return (static_cast<unsigned>(-value) << 1) | 1u;
}

std::int64_t DecodeSigned(std::uint64_t value)
{
    if ((value & 1) == 0)
        return static_cast<std::int64_t>(value >> 1);
    if (value != 1)
        return -static_cast<std::int64_t>(value >> 1);
    return std::numeric_limits<std::int64_t>::min();
}

std::uint64_t EncodeSigned(std::int64_t value)
{
    if (value == std::numeric_limits<std::int64_t>::min())
        return 1;
    if (value >= 0)
        return static_cast<std::uint64_t>(value) << 1;
    return (static_cast<std::uint64_t>(-value) << 1) | 1u;
}

RewriteBlock* FindChild(RewriteBlock& block, unsigned id)
{
    for (RewriteBlock::Entry& entry : block.entries)
    {
        if (entry.isBlock && entry.block->id == id)
            return entry.block.get();
    }
    return nullptr;
}

// An instruction's value operands are stored as the distance from the instruction that
// names them. A target below the first instruction - a constant, a global, a function -
// moves when a constant is appended, so every such distance grows by the same amount;
// a target inside the function does not, because both ends move together.
void ShiftConstantReferences(RewriteModule& module, RewriteBlock& body, unsigned delta,
                             unsigned localExtra, unsigned moduleValues)
{
    if (delta == 0)
        return;

    // A body's own constants and its arguments sit between the module's constants
    // and the instructions. Appending a module constant moves them (and the
    // instructions) but not the constants already in the module, so an absolute
    // reference moves only when it names one of the former.
    unsigned constants = 0;
    if (RewriteBlock* moduleBlock = FindChild(module.root, 8))
    {
        if (RewriteBlock* block = FindChild(*moduleBlock, 11))
        {
            for (const RewriteBlock::Entry& constant : block->entries)
            {
                if (!constant.isBlock && constant.record.code != 1)
                    ++constants;
            }
        }
    }
    const unsigned firstLocal = moduleValues + constants - delta;

    // An aggregate constant names its elements by absolute value id. A body's own
    // constants move with the instruction region, so an element that names one moves;
    // an element that names a module constant does not.
    for (RewriteBlock::Entry& entry : body.entries)
    {
        if (!entry.isBlock || entry.block->id != 11)
            continue;
        for (RewriteBlock::Entry& record : entry.block->entries)
        {
            if (record.isBlock || record.record.code != 7)
                continue;
            for (std::uint64_t& value : record.record.values)
            {
                if (value >= firstLocal)
                    value += delta;
            }
        }
    }

    unsigned instruction = 0;
    for (RewriteBlock::Entry& entry : body.entries)
    {
        if (entry.isBlock)
            continue;

        InstructionShape shape;
        if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
            continue;
        if (entry.record.code == 34 && entry.record.values.size() > 2)
            shape.producesValue =
                FunctionTypeReturnsValue(module, static_cast<unsigned>(entry.record.values[2]));

        for (const unsigned position : shape.absoluteOperands)
        {
            if (position < entry.record.values.size() && entry.record.values[position] >= firstLocal)
                entry.record.values[position] += delta;
        }
        for (const unsigned position : shape.signedValueOperands)
        {
            if (position >= entry.record.values.size())
                continue;
            const std::int64_t distance = DecodeSigned(entry.record.values[position]);
            const std::int32_t target = static_cast<std::int32_t>(
                static_cast<std::uint32_t>(instruction) - static_cast<std::uint32_t>(distance));
            if (target + static_cast<std::int32_t>(localExtra) < 0)
                entry.record.values[position] = EncodeSigned(distance + static_cast<std::int64_t>(delta));
        }
        for (unsigned position = 0; position < entry.record.values.size(); ++position)
        {
            const bool explicitValue =
                std::find(shape.valueOperands.begin(), shape.valueOperands.end(), position) != shape.valueOperands.end();
            if (!explicitValue && position < shape.trailingValuesFrom)
                continue;

            const std::int32_t target = static_cast<std::int32_t>(
                static_cast<std::uint32_t>(instruction) -
                static_cast<std::uint32_t>(entry.record.values[position]));
            // A function body's own constants and arguments sit between the module
            // values and the instructions; they move with the instructions, so only
            // a target that is still below them moves when a module constant is added.
            if (target + static_cast<std::int32_t>(localExtra) < 0)
                entry.record.values[position] += delta;
        }

        instruction += shape.producesValue ? 1 : 0;
    }
}

void Describe(const RewriteBlock& block, unsigned depth, std::string& out)
{
    for (const RewriteBlock::Entry& entry : block.entries)
    {
        if (!entry.isBlock)
            continue;
        out.append(depth * 2, ' ');
        out += "block " + std::to_string(entry.block->id) + " (" +
               std::to_string(entry.block->entries.size()) + " entries)";
        out += " codes:";
        for (const RewriteBlock::Entry& item : entry.block->entries)
            out += item.isBlock ? " [" + std::to_string(item.block->id) + "]" : " " + std::to_string(item.record.code);
        out += "\n";
        Describe(*entry.block, depth + 1, out);
    }
}

} // namespace

// The values a body defines before its first instruction: its arguments and the
// constants its own block carries, in definition order.
std::vector<unsigned> BodyLocalValues(RewriteModule& module)
{
    std::vector<unsigned> result;
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    if (moduleBlock == nullptr)
        return result;

    std::vector<unsigned> definedTypes;
    for (const RewriteBlock::Entry& entry : moduleBlock->entries)
    {
        if (entry.isBlock || entry.record.code != 8 || entry.record.values.size() < 3)
            continue;
        if (entry.record.values[2] == 0)
            definedTypes.push_back(static_cast<unsigned>(entry.record.values[0]));
    }

    std::map<unsigned, unsigned> functionParams;
    if (RewriteBlock* types = FindChild(*moduleBlock, 17))
    {
        unsigned id = 0;
        for (const RewriteBlock::Entry& entry : types->entries)
        {
            if (entry.isBlock)
                continue;
            const unsigned code = entry.record.code;
            if (code == 1 || code == 19)
                continue;
            if (code == 9 && entry.record.values.size() >= 2)
                functionParams[id] = static_cast<unsigned>(entry.record.values.size() - 2);
            ++id;
        }
    }

    std::size_t bodyIndex = 0;
    for (RewriteBlock::Entry& entry : moduleBlock->entries)
    {
        if (!entry.isBlock || entry.block->id != 12)
            continue;
        unsigned extra = 0;
        if (bodyIndex < definedTypes.size())
        {
            const auto found = functionParams.find(definedTypes[bodyIndex]);
            if (found != functionParams.end())
                extra = found->second;
        }
        for (const RewriteBlock::Entry& item : entry.block->entries)
        {
            if (!item.isBlock || item.block->id != 11)
                continue;
            for (const RewriteBlock::Entry& constant : item.block->entries)
            {
                if (constant.isBlock || constant.record.code == 1)
                    continue;
                ++extra;
            }
        }
        result.push_back(extra);
        ++bodyIndex;
    }
    return result;
}

bool FunctionTypeReturnsValue(RewriteModule& module, unsigned functionTypeId)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    RewriteBlock* types = moduleBlock ? FindChild(*moduleBlock, 17) : nullptr;
    if (types == nullptr)
        return true;

    std::map<unsigned, const RewriteBlock::Entry*> byId;
    unsigned id = 0;
    for (const RewriteBlock::Entry& entry : types->entries)
    {
        if (entry.isBlock)
            continue;
        const unsigned code = entry.record.code;
        if (code == 1 || code == 19)
            continue;
        byId[id++] = &entry;
    }

    const auto function = byId.find(functionTypeId);
    if (function == byId.end() || function->second->record.values.size() < 2)
        return true;
    const unsigned returnType = static_cast<unsigned>(function->second->record.values[1]);
    const auto type = byId.find(returnType);
    if (type == byId.end())
        return true;
    return type->second->record.code != 2; // TYPE_CODE_VOID
}

Result<void> AppendUndefConstant(RewriteModule& module, unsigned typeId)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    RewriteBlock* block = moduleBlock ? FindChild(*moduleBlock, 11) : nullptr;
    if (block == nullptr)
        return std::unexpected(MakeError("SR-DXIL-075", "the module has no constants block"));

    RewriteBlock::Entry setType;
    setType.isBlock = false;
    setType.record.code = 1;
    setType.record.values = {typeId};
    block->entries.push_back(std::move(setType));

    RewriteBlock::Entry undef;
    undef.isBlock = false;
    undef.record.code = 3;
    block->entries.push_back(std::move(undef));

    std::vector<RewriteBlock*> bodies = FunctionBodies(module);
    std::vector<unsigned> extras = BodyLocalValues(module);
    unsigned moduleValues = 0;
    for (const RewriteBlock::Entry& entry : moduleBlock->entries)
    {
        if (!entry.isBlock && (entry.record.code == 7 || entry.record.code == 8))
            ++moduleValues;
    }
    for (std::size_t index = 0; index < bodies.size(); ++index)
        ShiftConstantReferences(module, *bodies[index], 1,
                                index < extras.size() ? extras[index] : 0, moduleValues);
    return {};
}

Result<unsigned> AppendFunctionType(RewriteModule& module, unsigned returnType,
                                    const std::vector<unsigned>& parameters)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    RewriteBlock* types = moduleBlock ? FindChild(*moduleBlock, 17) : nullptr;
    if (types == nullptr)
        return std::unexpected(MakeError("SR-DXIL-076", "the module has no type block"));

    unsigned count = 0;
    for (const RewriteBlock::Entry& entry : types->entries)
    {
        if (!entry.isBlock && entry.record.code == 1 && !entry.record.values.empty())
            count = static_cast<unsigned>(entry.record.values.front());
    }

    RewriteBlock::Entry record;
    record.isBlock = false;
    record.record.code = 21; // function type in this dialect
    record.record.values.push_back(0);
    record.record.values.push_back(returnType);
    for (const unsigned parameter : parameters)
        record.record.values.push_back(parameter);
    types->entries.push_back(std::move(record));

    for (RewriteBlock::Entry& entry : types->entries)
    {
        if (!entry.isBlock && entry.record.code == 1 && !entry.record.values.empty())
            entry.record.values.front() = count + 1;
    }
    return count;
}

Result<unsigned> AppendStructConstant(RewriteModule& module, unsigned typeId,
                                      const std::vector<unsigned>& elements)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    RewriteBlock* block = moduleBlock ? FindChild(*moduleBlock, 11) : nullptr;
    if (block == nullptr)
        return std::unexpected(MakeError("SR-DXIL-077", "the module has no constants block"));

    RewriteBlock::Entry setType;
    setType.isBlock = false;
    setType.record.code = 1;
    setType.record.values = {typeId};
    block->entries.push_back(std::move(setType));

    RewriteBlock::Entry aggregate;
    aggregate.isBlock = false;
    aggregate.record.code = 7;
    for (const unsigned element : elements)
        aggregate.record.values.push_back(element);
    block->entries.push_back(std::move(aggregate));

    std::vector<RewriteBlock*> bodies = FunctionBodies(module);
    std::vector<unsigned> extras = BodyLocalValues(module);
    unsigned moduleValues = 0;
    for (const RewriteBlock::Entry& entry : moduleBlock->entries)
    {
        if (!entry.isBlock && (entry.record.code == 7 || entry.record.code == 8))
            ++moduleValues;
    }
    for (std::size_t index = 0; index < bodies.size(); ++index)
        ShiftConstantReferences(module, *bodies[index], 1,
                                index < extras.size() ? extras[index] : 0, moduleValues);

    const auto base = ValueBase(module);
    if (!base)
        return std::unexpected(base.error());
    return *base - 1;
}

Result<unsigned> AppendFunctionDeclaration(RewriteModule& module, const std::string& name,
                                           unsigned functionTypeId, unsigned templateValueId)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    if (moduleBlock == nullptr)
        return std::unexpected(MakeError("SR-DXIL-070", "the module block is missing"));

    RewriteBlock::Entry* templateRecord = nullptr;
    unsigned valueId = 0;
    unsigned moduleValues = 0;
    std::size_t insertAt = moduleBlock->entries.size();
    for (std::size_t index = 0; index < moduleBlock->entries.size(); ++index)
    {
        RewriteBlock::Entry& entry = moduleBlock->entries[index];
        if (entry.isBlock || (entry.record.code != 7 && entry.record.code != 8))
            continue;
        if (entry.record.code == 8 && valueId == templateValueId)
            templateRecord = &entry;
        ++moduleValues;
        ++valueId;
        insertAt = index + 1;
    }
    if (templateRecord == nullptr)
        return std::unexpected(MakeError("SR-DXIL-071", "the declaration to model the new one on is missing"));

    RewriteBlock::Entry declaration;
    declaration.isBlock = false;
    declaration.record = templateRecord->record;
    declaration.record.values[0] = functionTypeId;
    if (declaration.record.values.size() > 2)
        declaration.record.values[2] = 1; // a declaration
    moduleBlock->entries.insert(moduleBlock->entries.begin() + static_cast<std::ptrdiff_t>(insertAt),
                                std::move(declaration));

    const unsigned constants = *ValueBase(module) - moduleValues - 1;
    const std::int32_t threshold = -static_cast<std::int32_t>(constants);
    const unsigned newId = moduleValues;

    std::vector<RewriteBlock*> bodies = FunctionBodies(module);
    std::vector<unsigned> extras = BodyLocalValues(module);
    for (std::size_t bodyIndex = 0; bodyIndex < bodies.size(); ++bodyIndex)
    {
        RewriteBlock& body = *bodies[bodyIndex];
        const std::int32_t extra =
            static_cast<std::int32_t>(bodyIndex < extras.size() ? extras[bodyIndex] : 0);
        unsigned instruction = 0;
        for (RewriteBlock::Entry& entry : body.entries)
        {
            if (entry.isBlock)
                continue;
            InstructionShape shape;
            if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
                continue;
            if (entry.record.code == 34 && entry.record.values.size() > 2)
                shape.producesValue =
                    FunctionTypeReturnsValue(module, static_cast<unsigned>(entry.record.values[2]));
            for (unsigned position : shape.valueOperands)
            {
                if (position >= entry.record.values.size())
                    continue;
                const std::int32_t target = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(instruction) -
                    static_cast<std::uint32_t>(entry.record.values[position]));
                if (target + extra < threshold)
                    entry.record.values[position] += 1;
            }
            for (unsigned position : shape.signedValueOperands)
            {
                if (position >= entry.record.values.size())
                    continue;
                const std::int64_t distance = DecodeSigned(entry.record.values[position]);
                const std::int32_t target = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(instruction) - static_cast<std::uint32_t>(distance));
                if (target + extra < threshold)
                    entry.record.values[position] = EncodeSigned(distance + 1);
            }
            for (unsigned position : shape.absoluteOperands)
            {
                if (position < entry.record.values.size() &&
                    entry.record.values[position] >= newId)
                    entry.record.values[position] += 1;
            }
            instruction += shape.producesValue ? 1 : 0;
        }
    }

    // An aggregate constant in a body names its elements by absolute value id, and
    // every value below the instruction region moved up with the declaration.
    for (RewriteBlock* body : bodies)
    {
        for (RewriteBlock::Entry& entry : body->entries)
        {
            if (!entry.isBlock || entry.block->id != 11)
                continue;
            for (RewriteBlock::Entry& record : entry.block->entries)
            {
                if (record.isBlock || record.record.code != 7)
                    continue;
                for (std::uint64_t& value : record.record.values)
                    value += 1;
            }
        }
    }

    if (RewriteBlock* symbols = FindChild(*moduleBlock, 14))
    {
        for (RewriteBlock::Entry& entry : symbols->entries)
        {
            if (entry.isBlock || entry.record.code != 1 || entry.record.values.empty())
                continue;
            if (entry.record.values[0] >= newId)
                entry.record.values[0] += 1;
        }
        RewriteBlock::Entry symbol;
        symbol.isBlock = false;
        symbol.record.code = 1;
        symbol.record.values.push_back(newId);
        for (const char character : name)
            symbol.record.values.push_back(static_cast<unsigned char>(character));
        symbols->entries.push_back(std::move(symbol));
    }

    if (RewriteBlock* metadata = FindChild(*moduleBlock, 15))
    {
        for (RewriteBlock::Entry& entry : metadata->entries)
        {
            if (entry.isBlock || entry.record.code != 2 || entry.record.values.size() < 2)
                continue;
            if (entry.record.values[1] >= newId)
                entry.record.values[1] += 1;
        }
    }

    // An aggregate constant names its elements by absolute value id, and every
    // constant moved up when the declaration was inserted.
    if (RewriteBlock* constants = FindChild(*moduleBlock, 11))
    {
        for (RewriteBlock::Entry& entry : constants->entries)
        {
            if (entry.isBlock || entry.record.code != 7)
                continue;
            for (std::uint64_t& value : entry.record.values)
            {
                if (value >= newId)
                    value += 1;
            }
        }
    }

    return newId;
}

Result<void> RemoveFunctionDeclaration(RewriteModule& module, unsigned valueId)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    if (moduleBlock == nullptr)
        return std::unexpected(MakeError("SR-DXIL-072", "the module block is missing"));

    unsigned id = 0;
    unsigned moduleValues = 0;
    long long recordIndex = -1;
    for (std::size_t index = 0; index < moduleBlock->entries.size(); ++index)
    {
        const RewriteBlock::Entry& entry = moduleBlock->entries[index];
        if (entry.isBlock || (entry.record.code != 7 && entry.record.code != 8))
            continue;
        if (id == valueId)
        {
            if (entry.record.code != 8)
                return std::unexpected(MakeError("SR-DXIL-073", "the value to remove is not a function"));
            recordIndex = static_cast<long long>(index);
        }
        ++id;
        ++moduleValues;
    }
    if (recordIndex < 0)
        return std::unexpected(MakeError("SR-DXIL-074", "the function to remove is missing"));

    moduleBlock->entries.erase(moduleBlock->entries.begin() + recordIndex);

    const unsigned constants = *ValueBase(module) - (moduleValues - 1);
    const std::int32_t threshold = static_cast<std::int32_t>(valueId) -
                                   static_cast<std::int32_t>(moduleValues) -
                                   static_cast<std::int32_t>(constants);

    std::vector<RewriteBlock*> bodies = FunctionBodies(module);
    std::vector<unsigned> extras = BodyLocalValues(module);
    for (std::size_t bodyIndex = 0; bodyIndex < bodies.size(); ++bodyIndex)
    {
        RewriteBlock& body = *bodies[bodyIndex];
        const std::int32_t extra =
            static_cast<std::int32_t>(bodyIndex < extras.size() ? extras[bodyIndex] : 0);
        unsigned instruction = 0;
        for (RewriteBlock::Entry& entry : body.entries)
        {
            if (entry.isBlock)
                continue;
            InstructionShape shape;
            if (!DescribeInstruction(entry.record.code, entry.record.values, shape))
                continue;
            if (entry.record.code == 34 && entry.record.values.size() > 2)
                shape.producesValue =
                    FunctionTypeReturnsValue(module, static_cast<unsigned>(entry.record.values[2]));
            for (unsigned position : shape.valueOperands)
            {
                if (position >= entry.record.values.size())
                    continue;
                const std::int32_t target = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(instruction) -
                    static_cast<std::uint32_t>(entry.record.values[position]));
                // Removing a function lowers the instruction numbering, so a
                // reference to a function below the removed id gets one closer.
                if (target + extra < threshold)
                    entry.record.values[position] -= 1;
            }
            for (unsigned position : shape.signedValueOperands)
            {
                if (position >= entry.record.values.size())
                    continue;
                const std::int64_t distance = DecodeSigned(entry.record.values[position]);
                const std::int32_t target = static_cast<std::int32_t>(
                    static_cast<std::uint32_t>(instruction) - static_cast<std::uint32_t>(distance));
                if (target + extra < threshold)
                    entry.record.values[position] = EncodeSigned(distance - 1);
            }
            for (unsigned position : shape.absoluteOperands)
            {
                if (position < entry.record.values.size() &&
                    entry.record.values[position] >= valueId)
                    entry.record.values[position] -= 1;
            }
            instruction += shape.producesValue ? 1 : 0;
        }
    }

    // An aggregate constant in a body names its elements by absolute value id, and
    // every value below the instruction region moved down with the declaration.
    for (RewriteBlock* body : bodies)
    {
        for (RewriteBlock::Entry& entry : body->entries)
        {
            if (!entry.isBlock || entry.block->id != 11)
                continue;
            for (RewriteBlock::Entry& record : entry.block->entries)
            {
                if (record.isBlock || record.record.code != 7)
                    continue;
                for (std::uint64_t& value : record.record.values)
                    value -= 1;
            }
        }
    }

    if (RewriteBlock* symbols = FindChild(*moduleBlock, 14))
    {
        for (std::size_t index = 0; index < symbols->entries.size(); ++index)
        {
            RewriteBlock::Entry& entry = symbols->entries[index];
            if (entry.isBlock || entry.record.code != 1 || entry.record.values.empty())
                continue;
            if (entry.record.values[0] == valueId)
            {
                symbols->entries.erase(symbols->entries.begin() + static_cast<long long>(index));
                --index;
                continue;
            }
            if (entry.record.values[0] > valueId)
                entry.record.values[0] -= 1;
        }
    }

    if (RewriteBlock* metadata = FindChild(*moduleBlock, 15))
    {
        for (RewriteBlock::Entry& entry : metadata->entries)
        {
            if (entry.isBlock || entry.record.code != 2 || entry.record.values.size() < 2)
                continue;
            if (entry.record.values[1] > valueId)
                entry.record.values[1] -= 1;
        }
    }

    // Aggregate constants name their elements by absolute value id, and every
    // constant moved down when the declaration was removed.
    if (RewriteBlock* constants = FindChild(*moduleBlock, 11))
    {
        for (RewriteBlock::Entry& entry : constants->entries)
        {
            if (entry.isBlock || entry.record.code != 7)
                continue;
            for (std::uint64_t& value : entry.record.values)
            {
                if (value > valueId)
                    value -= 1;
            }
        }
    }

    return {};
}

Result<unsigned> FindNamedType(RewriteModule& module, const std::string& name)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    RewriteBlock* types = moduleBlock ? FindChild(*moduleBlock, 17) : nullptr;
    if (types == nullptr)
        return std::unexpected(MakeError("SR-DXIL-078", "the module has no type block"));

    unsigned id = 0;
    bool named = false;
    std::string pending;
    for (const RewriteBlock::Entry& entry : types->entries)
    {
        if (entry.isBlock)
            continue;
        const unsigned code = entry.record.code;
        if (code == 1)
            continue;
        if (code == 19)
        {
            pending.assign(entry.record.values.begin(), entry.record.values.end());
            named = true;
            continue;
        }
        if (code == 20 && named && pending == name)
            return id;
        named = false;
        ++id;
    }
    return ~0u;
}

namespace {

Result<unsigned> AppendTypeRecord(RewriteModule& module, unsigned code,
                                  std::vector<std::uint64_t> values)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    RewriteBlock* types = moduleBlock ? FindChild(*moduleBlock, 17) : nullptr;
    if (types == nullptr)
        return std::unexpected(MakeError("SR-DXIL-078", "the module has no type block"));

    unsigned count = 0;
    for (const RewriteBlock::Entry& entry : types->entries)
    {
        if (!entry.isBlock && entry.record.code == 1 && !entry.record.values.empty())
            count = static_cast<unsigned>(entry.record.values.front());
    }

    RewriteBlock::Entry record;
    record.isBlock = false;
    record.record.code = code;
    record.record.values = std::move(values);
    types->entries.push_back(std::move(record));

    for (RewriteBlock::Entry& entry : types->entries)
    {
        if (!entry.isBlock && entry.record.code == 1 && !entry.record.values.empty())
            entry.record.values.front() = count + 1;
    }
    return count;
}

} // namespace

Result<unsigned> AppendVectorType(RewriteModule& module, unsigned elementType, unsigned count)
{
    return AppendTypeRecord(module, 12, {count, elementType});
}

Result<unsigned> AppendArrayType(RewriteModule& module, unsigned elementType, unsigned count)
{
    return AppendTypeRecord(module, 11, {count, elementType});
}

Result<unsigned> AppendPointerType(RewriteModule& module, unsigned elementType)
{
    return AppendTypeRecord(module, 8, {elementType, 0});
}

Result<unsigned> AppendNamedStruct(RewriteModule& module, const std::string& name,
                                   const std::vector<unsigned>& fields)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    if (moduleBlock == nullptr)
        return std::unexpected(MakeError("SR-DXIL-054", "the bitstream has no module block"));
    RewriteBlock* types = FindChild(*moduleBlock, 17);
    if (types == nullptr)
        return std::unexpected(MakeError("SR-DXIL-061", "the module has no type block"));

    // NUMENTRY is the first record of the type block: the count the reader expects to
    // find defined before it reaches any function.
    unsigned count = 0;
    for (const RewriteBlock::Entry& entry : types->entries)
    {
        if (!entry.isBlock && entry.record.code == 1 && !entry.record.values.empty())
            count = static_cast<unsigned>(entry.record.values.front());
    }

    // The name is its own record, immediately before the struct that carries it.
    RewriteBlock::Entry named;
    named.isBlock = false;
    named.record.code = 19;
    for (const char character : name)
        named.record.values.push_back(static_cast<unsigned char>(character));
    types->entries.push_back(std::move(named));

    RewriteBlock::Entry structure;
    structure.isBlock = false;
    structure.record.code = 20;
    structure.record.values.push_back(0); // not packed
    for (const unsigned field : fields)
        structure.record.values.push_back(field);
    types->entries.push_back(std::move(structure));

    for (RewriteBlock::Entry& entry : types->entries)
    {
        if (!entry.isBlock && entry.record.code == 1 && !entry.record.values.empty())
            entry.record.values.front() = count + 1;
    }

    return count; // the new type's id
}

Result<unsigned> AppendIntConstant(RewriteModule& module, unsigned typeId, std::uint64_t bits)
{
    RewriteBlock* moduleBlock = FindChild(module.root, 8);
    if (moduleBlock == nullptr)
        return std::unexpected(MakeError("SR-DXIL-054", "the bitstream has no module block"));
    RewriteBlock* constants = FindChild(*moduleBlock, 11);
    if (constants == nullptr)
        return std::unexpected(MakeError("SR-DXIL-060", "the module has no constants block"));

    RewriteBlock::Entry setType;
    setType.isBlock = false;
    setType.record.code = kCstSetType;
    setType.record.values = {typeId};
    constants->entries.push_back(std::move(setType));

    RewriteBlock::Entry integer;
    integer.isBlock = false;
    integer.record.code = kCstInteger;
    integer.record.values = {RotateSign(static_cast<std::int64_t>(bits))};
    constants->entries.push_back(std::move(integer));

    // One value was added below the instruction region, so every reference that points
    // there moves by one. A body's arguments and its own constants move with it.
    std::vector<RewriteBlock*> bodies = FunctionBodies(module);
    std::vector<unsigned> extras = BodyLocalValues(module);
    unsigned moduleValues = 0;
    if (RewriteBlock* block = FindChild(module.root, 8))
    {
        for (const RewriteBlock::Entry& entry : block->entries)
        {
            if (!entry.isBlock && (entry.record.code == 7 || entry.record.code == 8))
                ++moduleValues;
        }
    }
    for (std::size_t index = 0; index < bodies.size(); ++index)
        ShiftConstantReferences(module, *bodies[index], 1, index < extras.size() ? extras[index] : 0, moduleValues);

    return 0xFFFFFFFFu; // the caller resolves the id through ValueBase when it needs it
}

std::string DumpBlocks(const RewriteModule& module)
{
    std::string out = "block 0 (" + std::to_string(module.root.entries.size()) + " entries)\n";
    Describe(module.root, 1, out);
    return out;
}

} // namespace SR::Backend::DXIL
