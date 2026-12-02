#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "SR/Common/Diagnostic.hpp"

namespace SR::Backend::DXIL {

// One record of a bitstream block: the code the block defines, and its operands.
struct RewriteRecord
{
    unsigned code = 0;
    std::vector<std::uint64_t> values;
};

struct RewriteBlock;

// A bitstream block with the entries in the order they appear, so a block that sits
// between two records of its parent is re-emitted between them.
struct RewriteBlock
{
    struct Entry
    {
        bool isBlock = false;
        RewriteRecord record;                // isBlock == false
        std::unique_ptr<RewriteBlock> block; // isBlock == true
    };

    unsigned id = 0;
    unsigned codeSize = 3;
    std::vector<Entry> entries;
};

// A whole bitstream module: the top-level block (id 0 is the module) and the blocks
// it contains.
struct RewriteModule
{
    RewriteBlock root;
};

// One instruction to insert: its code and operands, with the value operands stated as
// absolute value ids (a module value, a constant, or an instruction's value id). The
// rewriter encodes them relative to the instruction that carries them.
struct InsertedRecord
{
    unsigned code = 0;
    std::vector<std::uint64_t> values;
    // Indices into `values` that are value references, and a point from which every
    // remaining operand is one (a call's argument list).
    std::vector<unsigned> valueOperands;
    unsigned trailingValuesFrom = ~0u;
    // Whether the record produces a value, so the instructions after it shift by one.
    bool producesValue = false;
};

// Read a bitstream into blocks and records. Abbreviations are decoded, and the
// result is re-emitted without them, which is legal bitcode and independent of how
// the original packed its records.
[[nodiscard]] Result<RewriteModule> ReadBitstream(std::span<const std::uint8_t> bitcode);

// Write the module back, uncompressed and unabbreviated.
[[nodiscard]] Result<std::vector<std::uint8_t>> WriteBitstream(const RewriteModule& module);

// Copy a module unchanged through the reader and the writer. Used to prove the pair
// reproduces what LLVM accepts before anything is inserted.
[[nodiscard]] Result<std::vector<std::uint8_t>> RoundTripBitcode(std::span<const std::uint8_t> bitcode);

// The block tree of a module: every block id with the number of its entries, nested.
// The rewriter's placement decisions hang off this structure, and so does any
// diagnosis of a module whose records are not where one expects them.
[[nodiscard]] std::string DumpBlocks(const RewriteModule& module);

// Append an integer constant to the module's constant pool, declared over `typeId`.
// Every instruction's reference to a value below the instruction region moves by one,
// which is what this rewrites; references inside a function do not move.
[[nodiscard]] Result<unsigned> AppendIntConstant(RewriteModule& module, unsigned typeId, std::uint64_t bits);

// Whether a call to this function type yields a value. A call to a void function does
// not, and counting it as one moves every later reference by a value.
[[nodiscard]] bool FunctionTypeReturnsValue(RewriteModule& module, unsigned functionTypeId);

// Append an external function declaration with `functionTypeId`, cloning the linkage
// and attributes of the declaration `templateValueId`. Returns its value id. Every
// module value after it moves by one, which this rewrites.
[[nodiscard]] Result<unsigned> AppendFunctionDeclaration(RewriteModule& module,
                                                         const std::string& name,
                                                         unsigned functionTypeId,
                                                         unsigned templateValueId);

// Remove an external function declaration. Every module value after it moves down.
[[nodiscard]] Result<void> RemoveFunctionDeclaration(RewriteModule& module, unsigned valueId);

// Append an undef constant of `typeId`.
[[nodiscard]] Result<void> AppendUndefConstant(RewriteModule& module, unsigned typeId);

// Append a function type and return its id.
[[nodiscard]] Result<unsigned> AppendFunctionType(RewriteModule& module, unsigned returnType,
                                                  const std::vector<unsigned>& parameters);

// Append a constant struct with the given element values and return its value id.
[[nodiscard]] Result<unsigned> AppendStructConstant(RewriteModule& module, unsigned typeId,
                                                    const std::vector<unsigned>& elements);

// Find a named struct type by its bitcode name. Returns ~0u when the module has none.
[[nodiscard]] Result<unsigned> FindNamedType(RewriteModule& module, const std::string& name);

// Append a vector type and return its id.
[[nodiscard]] Result<unsigned> AppendVectorType(RewriteModule& module, unsigned elementType,
                                                unsigned count);

// Append an array type and return its id.
[[nodiscard]] Result<unsigned> AppendArrayType(RewriteModule& module, unsigned elementType,
                                               unsigned count);

// Append a pointer type in address space 0 and return its id.
[[nodiscard]] Result<unsigned> AppendPointerType(RewriteModule& module, unsigned elementType);

// Append a named struct type and return its id. The type block's entry count is bumped
// with it, because the reader expects every id it can be handed to be defined before the
// first function.
[[nodiscard]] Result<unsigned> AppendNamedStruct(RewriteModule& module, const std::string& name,
                                                 const std::vector<unsigned>& fields);

// How many values the module has before the first function body: one per global and
// one per function declaration, then one per constant. Instruction value ids start
// there, which is what makes an absolute id meaningful.
[[nodiscard]] Result<unsigned> ValueBase(const RewriteModule& module);

// The body blocks of the functions in definition order (the ones with bodies, which
// is the order the bodies appear in the stream).
[[nodiscard]] std::vector<RewriteBlock*> FunctionBodies(RewriteModule& module);

// Insert `records` after the `afterInstruction`-th value-producing instruction of the
// body (0 = before the first), and shift every reference that pointed before the
// insertion point so it still points at the same value. A reference that pointed
// after it does not move: both ends shift together. `valueBase` overrides the value
// id of the body's first instruction when the body carries values of its own (its
// arguments and a function-local constants block), which the module count does not
// see.
[[nodiscard]] Result<void> InsertInstructions(RewriteModule& module, unsigned bodyIndex,
                                              unsigned afterInstruction,
                                              const std::vector<InsertedRecord>& records,
                                              unsigned valueBase = 0);

// The shape of a function-body record: which operands are value references and
// whether it produces a value. Anything not described is refused rather than guessed
// at, because a wrong answer moves a reference by one value and the module still
// parses.
struct InstructionShape
{
    // Explicit value operands, and a point from which every remaining operand is one.
    std::vector<unsigned> valueOperands;
    unsigned trailingValuesFrom = ~0u;
    // Operands that hold an absolute value id rather than a distance: an alloca's
    // element count.
    std::vector<unsigned> absoluteOperands;
    // Operands whose distance is stored sign-rotated (a phi's incoming values).
    std::vector<unsigned> signedValueOperands;
    bool producesValue = false;
};

[[nodiscard]] bool DescribeInstruction(unsigned code, InstructionShape& shape);

// The same description for one concrete record. Several instructions state their
// value operands by position in a list (a phi alternates value and block, a gep has
// one pointer and any number of indices, a branch carries its condition third), so
// the record's shape is what decides which operands are references.
[[nodiscard]] bool DescribeInstruction(unsigned code, const std::vector<std::uint64_t>& values,
                                       InstructionShape& shape);

// Duplicate the first value-producing instruction of the first function body and
// insert it after itself. Nothing depends on the result: it exists so that the
// renumbering is exercised by every reference that follows, and a module that still
// validates proves the shift is right.
[[nodiscard]] Result<std::vector<std::uint8_t>> InsertProbe(std::span<const std::uint8_t> bitcode);

} // namespace SR::Backend::DXIL
