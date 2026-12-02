#include "SR/Backend/DXIL/Lower.hpp"

#include <bit>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "SR/Backend/DXIL/IR.hpp"
#include "Container.hpp"

namespace SR::Backend::DXIL {
namespace {

// DXIL's intrinsic opcodes, from DxilOperations.cpp. A call states the opcode as
// its first argument, and the validator checks it against the callee.
constexpr std::uint32_t kThreadIdOpcode = 93;
constexpr std::uint32_t kCreateHandleOpcode = 57;
constexpr std::uint32_t kBufferStoreOpcode = 69;
constexpr std::uint32_t kBufferLoadOpcode = 68;
constexpr std::uint32_t kCountBitsOpcode = 31;
constexpr std::uint32_t kBarrierOpcode = 80;
// The unary float group of dx.op.unary (DxilConstants.h).
constexpr std::uint32_t kUnaryFAbs = 6;
constexpr std::uint32_t kUnaryCos = 12;
constexpr std::uint32_t kUnarySin = 13;
constexpr std::uint32_t kUnaryExp = 21;
constexpr std::uint32_t kUnaryFrc = 22;
constexpr std::uint32_t kUnaryLog = 23;
constexpr std::uint32_t kUnarySqrt = 24;
constexpr std::uint32_t kUnaryRsqrt = 25;
constexpr std::uint32_t kUnaryRoundNe = 26;
constexpr std::uint32_t kUnaryRoundNi = 27;
constexpr std::uint32_t kUnaryRoundPi = 28;
constexpr std::uint32_t kUnaryRoundZ = 29;
// The unary bit group.
constexpr std::uint32_t kUnaryBfrev = 30;
constexpr std::uint32_t kUnaryFirstbitLo = 32;
constexpr std::uint32_t kUnaryFirstbitHi = 33;
// The binary float/int group of dx.op.binary (DxilConstants.h).
constexpr std::uint32_t kBinaryFMax = 35;
constexpr std::uint32_t kBinaryFMin = 36;
constexpr std::uint32_t kBinaryIMax = 37;
constexpr std::uint32_t kBinaryIMin = 38;
constexpr std::uint32_t kBinaryUMax = 39;
constexpr std::uint32_t kBinaryUMin = 40;
constexpr std::uint32_t kWaveReadLaneFirstOpcode = 118;
constexpr std::uint32_t kWaveReadLaneAtOpcode = 117;
constexpr std::uint32_t kWaveActiveBallotOpcode = 116;
// BarrierMode (DxilConstants.h): the modes are flags, and a group-wide barrier is a
// fence plus the thread-group sync.
constexpr std::uint32_t kBarrierSyncThreadGroup = 0x1;
constexpr std::uint32_t kBarrierUavFenceGlobal = 0x2;
constexpr std::uint32_t kBarrierTgsmFence = 0x8;
constexpr std::uint8_t kResourceClassUav = 1;

Diagnostic MakeError(std::string code, std::string message, std::uint32_t offset)
{
    return Diagnostic::Error(std::move(code), std::move(message), offset);
}

TypeId MapType(const IL::Module& module, IL::TypeId type)
{
    if (type == IL::InvalidType)
        return TypeId::Void;
    const IL::Type& value = module.types.Get(type);
    switch (value.kind)
    {
    case IL::TypeKind::Void:
        return TypeId::Void;
    case IL::TypeKind::Mask:
        return TypeId::I1;
    case IL::TypeKind::Int:
        switch (value.width)
        {
        case 1:
            return TypeId::I1;
        case 8:
            return TypeId::I8;
        case 16:
            return TypeId::I16;
        case 32:
            return TypeId::I32;
        case 64:
            return TypeId::I64;
        default:
            return TypeId::I32;
        }
    case IL::TypeKind::Float:
        return value.floatFormat == IL::FloatFormat::F64 ? TypeId::F64 : TypeId::F32;
    case IL::TypeKind::Pointer:
        return TypeId::Ptr;
    default:
        return TypeId::I32;
    }
}

// What a pointer type addresses.
TypeId MapPointee(const IL::Module& module, IL::TypeId type)
{
    if (type == IL::InvalidType)
        return TypeId::I32;
    const IL::Type& value = module.types.Get(type);
    if (value.kind != IL::TypeKind::Pointer)
        return MapType(module, type);
    return MapType(module, value.element);
}

std::optional<InstructionId> BinaryId(IL::BinaryOp op)
{
    switch (op)
    {
    case IL::BinaryOp::IAdd:
        return InstructionId::Add;
    case IL::BinaryOp::ISub:
        return InstructionId::Sub;
    case IL::BinaryOp::IMul:
        return InstructionId::Mul;
    case IL::BinaryOp::UDiv:
        return InstructionId::UDiv;
    case IL::BinaryOp::SDiv:
        return InstructionId::SDiv;
    case IL::BinaryOp::URem:
        return InstructionId::URem;
    case IL::BinaryOp::SRem:
        return InstructionId::SRem;
    case IL::BinaryOp::FAdd:
        return InstructionId::FAdd;
    case IL::BinaryOp::FSub:
        return InstructionId::FSub;
    case IL::BinaryOp::FMul:
        return InstructionId::FMul;
    case IL::BinaryOp::FDiv:
        return InstructionId::FDiv;
    case IL::BinaryOp::FRem:
        return InstructionId::FRem;
    case IL::BinaryOp::And:
        return InstructionId::And;
    case IL::BinaryOp::Or:
        return InstructionId::Or;
    case IL::BinaryOp::Xor:
        return InstructionId::Xor;
    case IL::BinaryOp::Shl:
        return InstructionId::Shl;
    case IL::BinaryOp::LShr:
        return InstructionId::LShr;
    case IL::BinaryOp::AShr:
        return InstructionId::AShr;
    default:
        return std::nullopt;
    }
}

struct Predicate
{
    bool floating = false;
    std::string text;
};

std::optional<Predicate> ComparePredicate(IL::CompareOp op)
{
    using IL::CompareOp;
    switch (op)
    {
    case CompareOp::IEq:
        return Predicate{false, "eq"};
    case CompareOp::INe:
        return Predicate{false, "ne"};
    case CompareOp::ILt:
        return Predicate{false, "slt"};
    case CompareOp::ILe:
        return Predicate{false, "sle"};
    case CompareOp::IGt:
        return Predicate{false, "sgt"};
    case CompareOp::IGe:
        return Predicate{false, "sge"};
    case CompareOp::ULt:
        return Predicate{false, "ult"};
    case CompareOp::ULe:
        return Predicate{false, "ule"};
    case CompareOp::UGt:
        return Predicate{false, "ugt"};
    case CompareOp::UGe:
        return Predicate{false, "uge"};
    case CompareOp::FOrdEq:
        return Predicate{true, "oeq"};
    case CompareOp::FOrdNe:
        return Predicate{true, "one"};
    case CompareOp::FOrdLt:
        return Predicate{true, "olt"};
    case CompareOp::FOrdLe:
        return Predicate{true, "ole"};
    case CompareOp::FOrdGt:
        return Predicate{true, "ogt"};
    case CompareOp::FOrdGe:
        return Predicate{true, "oge"};
    case CompareOp::UEq:
        return Predicate{false, "eq"};
    case CompareOp::UNe:
        return Predicate{false, "ne"};
    case CompareOp::FUnordEq:
        return Predicate{true, "ueq"};
    case CompareOp::FUnordNe:
        return Predicate{true, "une"};
    case CompareOp::FUnordLt:
        return Predicate{true, "ult"};
    case CompareOp::FUnordLe:
        return Predicate{true, "ule"};
    case CompareOp::FUnordGt:
        return Predicate{true, "ugt"};
    case CompareOp::FUnordGe:
        return Predicate{true, "uge"};
    default:
        return std::nullopt;
    }
}

class Lowering
{
public:
    explicit Lowering(const IL::Module& module) : m_module(module) {}

    Result<Program> Build()
    {
        if (m_module.stage != IL::Stage::Compute)
            return std::unexpected(
                MakeError("SR-DXIL-001", "the DXIL backend lowers compute shaders only", 0));
        if (m_module.functions.empty())
            return std::unexpected(MakeError("SR-DXIL-002", "module has no function", 0));

        const IL::Function& source = m_module.functions.front();
        m_function = m_program.AddFunction("main", TypeId::Void);
        // The thread group size is the module's, and both the metadata and the
        // pipeline state validation record state it.
        m_program.workgroupSize = m_module.executionModes.workgroupSize;

        // One DXIL block per IL block; the entry block already exists.
        for (std::size_t index = 1; index < source.blocks.size(); ++index)
            (void)m_function->AddBlock(LabelOf(index));

        for (std::size_t index = 0; index < source.blocks.size(); ++index)
        {
            m_block = index;
            const IL::Block& body = source.blocks[index];
            for (const IL::Instruction& instruction : body.body)
            {
                const auto emitted = Emit(source, instruction);
                if (!emitted)
                    return std::unexpected(emitted.error());
            }
            const auto terminator = EmitTerminator(source, body.terminator);
            if (!terminator)
                return std::unexpected(terminator.error());
        }

        // The validator derives the shader's flags from the module, so the module
        // has to state the ones it actually used.
        m_program.usesInt64 = UsesInt64(m_program);
        m_program.usesFloat64 = UsesFloat64(m_program);

        return std::move(m_program);
    }

private:
    // A module does 64-bit integer arithmetic when any value it builds or moves is
    // i64: that is what sets m_bInt64Ops in DxilShaderFlags, and with it the
    // ShaderFeatureInfo_Int64Ops bit the feature part must carry.
    static bool UsesInt64(const Program& program)
    {
        for (const auto& function : program.functions)
        {
            for (const Block& block : function->blocks)
            {
                for (const Instruction& instruction : block.instructions)
                {
                    const InstructionData& data = instruction.Data();
                    if (data.resultType == TypeId::I64)
                        return true;
                    for (const Value& operand : data.operands)
                    {
                        if (operand.type == TypeId::I64 || operand.pointee == TypeId::I64)
                            return true;
                    }
                }
            }
        }
        return false;
    }

    // A module does double-precision arithmetic when any value it builds or moves
    // is f64: that is what sets m_bEnableDoublePrecision, and with it the
    // ShaderFeatureInfo_Doubles bit the feature part must carry.
    static bool UsesFloat64(const Program& program)
    {
        for (const auto& function : program.functions)
        {
            for (const Block& block : function->blocks)
            {
                for (const Instruction& instruction : block.instructions)
                {
                    const InstructionData& data = instruction.Data();
                    if (data.resultType == TypeId::F64)
                        return true;
                    for (const Value& operand : data.operands)
                    {
                        if (operand.type == TypeId::F64 || operand.pointee == TypeId::F64)
                            return true;
                    }
                }
            }
        }
        return false;
    }

    [[nodiscard]] static std::string LabelOf(std::size_t block)
    {
        return block == 0 ? "entry" : "block" + std::to_string(block);
    }

    [[nodiscard]] Result<Value> Operand(const IL::Function& function, IL::ValueId id)
    {
        if (const auto it = m_values.find(id); it != m_values.end())
            return it->second;

        const IL::Value& value = function.values.at(id);
        if (value.kind != IL::ValueKind::Constant)
            return std::unexpected(
                MakeError("SR-DXIL-003", "operand is neither a lowered value nor a constant", 0));

        const IL::Constant& constant = m_module.constants.at(value.index);
        const TypeId type = MapType(m_module, constant.type);
        const IL::Type& sourceType = m_module.types.Get(constant.type);
        Value lowered = sourceType.kind == IL::TypeKind::Float
                            ? Value::ConstantFloat(
                                  static_cast<double>(std::bit_cast<float>(
                                      static_cast<std::uint32_t>(constant.bits))),
                                  type)
                            : Value::ConstantInt(constant.bits, type);
        (void)m_values.emplace(id, lowered);
        return lowered;
    }

    [[nodiscard]] Result<void> Emit(const IL::Function& function, const IL::Instruction& instruction)
    {
        switch (instruction.op)
        {
        case IL::Op::Binary:
        {
            // The minima and maxima are dx.op.binary opcodes, not LLVM instructions:
            // min/max have no IR form, and the opcode carries the comparison the
            // hardware performs (FMin is "a if a < b, else b", which keeps the
            // non-NaN operand rather than the fcmp/select pair would).
            std::uint32_t comparison = 0;
            switch (static_cast<IL::BinaryOp>(instruction.subop))
            {
            case IL::BinaryOp::FMin:
                comparison = kBinaryFMin;
                break;
            case IL::BinaryOp::FMax:
                comparison = kBinaryFMax;
                break;
            case IL::BinaryOp::SMin:
                comparison = kBinaryIMin;
                break;
            case IL::BinaryOp::SMax:
                comparison = kBinaryIMax;
                break;
            case IL::BinaryOp::UMin:
                comparison = kBinaryUMin;
                break;
            case IL::BinaryOp::UMax:
                comparison = kBinaryUMax;
                break;
            default:
                break;
            }

            const auto id = comparison != 0 ? std::optional<InstructionId>() : BinaryId(static_cast<IL::BinaryOp>(instruction.subop));
            if (comparison == 0 && !id)
                return std::unexpected(MakeError("SR-DXIL-004", "binary operator is not modelled", 0));
            const auto left = Operand(function, instruction.operands[0]);
            if (!left)
                return std::unexpected(left.error());
            const auto right = Operand(function, instruction.operands[1]);
            if (!right)
                return std::unexpected(right.error());
            Value leftValue = *left;
            Value rightValue = *right;
            if (left->type != right->type)
            {
                if (left->type == TypeId::I1)
                    leftValue = Widen(*left, right->type);
                else if (right->type == TypeId::I1)
                    rightValue = Widen(*right, left->type);
            }

            if (comparison != 0)
            {
                const bool floating = leftValue.type == TypeId::F32 || leftValue.type == TypeId::F64;
                Push(instruction, Instructions::Call(floating ? "dx.op.binary.f32" : "dx.op.binary.i32",
                                                     floating ? leftValue.type : TypeId::I32,
                                                     Value::ConstantInt(comparison, TypeId::I32), leftValue,
                                                     rightValue));
                return {};
            }

            Push(instruction, Instructions::Create(*id, leftValue, rightValue));
            return {};
        }
        case IL::Op::Unary:
        {
            const auto value = Operand(function, instruction.operands[0]);
            if (!value)
                return std::unexpected(value.error());
            switch (static_cast<IL::UnaryOp>(instruction.subop))
            {
            case IL::UnaryOp::Not:
            {
                const Value ones = value->type == TypeId::I1 ? Value::ConstantInt(1, TypeId::I1)
                                                             : Value::ConstantInt(~0ull, value->type);
                Push(instruction, Instructions::Create(InstructionId::Xor, *value, ones));
                return {};
            }
            case IL::UnaryOp::Neg:
                Push(instruction, Instructions::Create(InstructionId::Neg, *value));
                return {};
            case IL::UnaryOp::FAbs:
            case IL::UnaryOp::Sqrt:
            case IL::UnaryOp::Rsq:
            case IL::UnaryOp::Fract:
            case IL::UnaryOp::Exp2:
            case IL::UnaryOp::Log2:
            case IL::UnaryOp::Sin:
            case IL::UnaryOp::Cos:
            case IL::UnaryOp::Floor:
            case IL::UnaryOp::Ceil:
            case IL::UnaryOp::Trunc:
            case IL::UnaryOp::RoundEven:
            {
                // dx.op.unary.f32/i32 carries the operation as an opcode: DXIL has no
                // llvm.fabs/sqrt/floor calls, which is what dxc's own output shows -
                // the whole maths library is one entry point.
                std::uint32_t opcode = kUnaryFAbs;
                switch (static_cast<IL::UnaryOp>(instruction.subop))
                {
                case IL::UnaryOp::Sqrt:
                    opcode = kUnarySqrt;
                    break;
                case IL::UnaryOp::Rsq:
                    opcode = kUnaryRsqrt;
                    break;
                case IL::UnaryOp::Fract:
                    opcode = kUnaryFrc;
                    break;
                case IL::UnaryOp::Exp2:
                    opcode = kUnaryExp;
                    break;
                case IL::UnaryOp::Log2:
                    opcode = kUnaryLog;
                    break;
                case IL::UnaryOp::Sin:
                    opcode = kUnarySin;
                    break;
                case IL::UnaryOp::Cos:
                    opcode = kUnaryCos;
                    break;
                case IL::UnaryOp::Floor:
                    opcode = kUnaryRoundNi;
                    break;
                case IL::UnaryOp::Ceil:
                    opcode = kUnaryRoundPi;
                    break;
                case IL::UnaryOp::Trunc:
                    opcode = kUnaryRoundZ;
                    break;
                case IL::UnaryOp::RoundEven:
                    opcode = kUnaryRoundNe;
                    break;
                default:
                    break;
                }

                const bool wide = value->type == TypeId::F64;
                Push(instruction, Instructions::Call(wide ? "dx.op.unary.f64" : "dx.op.unary.f32",
                                                     wide ? TypeId::F64 : TypeId::F32,
                                                     Value::ConstantInt(opcode, TypeId::I32), *value));
                return {};
            }
            case IL::UnaryOp::Rcp:
            {
                // There is no reciprocal opcode: 1.0 / x is the division itself.
                const Value one = Value::ConstantFloat(1.0, value->type);
                Push(instruction, Instructions::Create(InstructionId::FDiv, one, *value));
                return {};
            }
            case IL::UnaryOp::PopCount:
                // dx.op.unaryBits.i32 with Countbits = 31 (DxilConstants.h): the unary bit
                // operations share one dx.op entry point and select with the opcode.
                Push(instruction, Instructions::Call("dx.op.unaryBits.i32", TypeId::I32,
                                                     Value::ConstantInt(kCountBitsOpcode, TypeId::I32), *value));
                return {};
            case IL::UnaryOp::BitReverse:
            case IL::UnaryOp::Clz:
            case IL::UnaryOp::Ctz:
            {
                // The unary bit group: dx.op.unaryBits.i32 with Bfrev = 30,
                // FirstbitLo = 32 and FirstbitHi = 33 (DxilConstants.h).
                if (static_cast<IL::UnaryOp>(instruction.subop) == IL::UnaryOp::BitReverse)
                {
                    Push(instruction, Instructions::Call("dx.op.unaryBits.i32", TypeId::I32,
                                                         Value::ConstantInt(kUnaryBfrev, TypeId::I32), *value));
                    return {};
                }

                if (static_cast<IL::UnaryOp>(instruction.subop) == IL::UnaryOp::Ctz)
                {
                    // FirstbitLo is the index of the lowest set bit, and -1 when there
                    // is none, which is what the hardware's count-trailing-zeros gives
                    // for zero as well.
                    Push(instruction, Instructions::Call("dx.op.unaryBits.i32", TypeId::I32,
                                                         Value::ConstantInt(kUnaryFirstbitLo, TypeId::I32), *value));
                    return {};
                }

                // clz is 31 minus the index of the highest set bit; for zero that is
                // 31 - (-1) = 32, the width, which is what the hardware reports.
                const auto highest = Instructions::Call("dx.op.unaryBits.i32", TypeId::I32,
                                                        Value::ConstantInt(kUnaryFirstbitHi, TypeId::I32), *value);
                m_function->blocks[m_block].instructions.push_back(highest);
                Push(instruction, Instructions::Create(InstructionId::Sub,
                                                       Value::ConstantInt(31, TypeId::I32), highest));
                return {};
            }
            default:
                return std::unexpected(MakeError("SR-DXIL-005", "unary operator is not modelled", 0));
            }
        }
        case IL::Op::Ternary:
        {
            const auto first = Operand(function, instruction.operands[0]);
            if (!first)
                return std::unexpected(first.error());
            const auto second = Operand(function, instruction.operands[1]);
            if (!second)
                return std::unexpected(second.error());
            const auto third = Operand(function, instruction.operands[2]);
            if (!third)
                return std::unexpected(third.error());

            const bool floating = first->type == TypeId::F32 || first->type == TypeId::F64;
            switch (static_cast<IL::TernaryOp>(instruction.subop))
            {
            case IL::TernaryOp::Fma:
                // DXIL has neither a fused multiply-add opcode nor llvm.fma: the
                // validator answers "External function 'llvm.fma.f32' is not a DXIL
                // function". Folding it into a multiply and an add would change one
                // rounding, so it is refused rather than approximated.
                return std::unexpected(MakeError(
                    "SR-DXIL-010", "fused multiply-add has no DXIL form: a mul and an add would round differently",
                    0));
            case IL::TernaryOp::IMad:
            case IL::TernaryOp::MulAdd:
            {
                // An unfused multiply-add is the two operations it names, which is
                // exactly what the IL asked for: no rounding difference is introduced.
                const auto product = Instructions::Create(floating ? InstructionId::FMul : InstructionId::Mul,
                                                          *first, *second);
                m_function->blocks[m_block].instructions.push_back(product);
                Push(instruction, Instructions::Create(floating ? InstructionId::FAdd : InstructionId::Add,
                                                       product, *third));
                return {};
            }
            default:
                return std::unexpected(MakeError(
                    "SR-DXIL-010", "IL operation is not modelled: ternary",
                    0));
            }
        }
        case IL::Op::Compare:
        {
            const auto predicate = ComparePredicate(static_cast<IL::CompareOp>(instruction.subop));
            if (!predicate)
                return std::unexpected(MakeError("SR-DXIL-006", "comparison is not modelled", 0));
            const auto left = Operand(function, instruction.operands[0]);
            if (!left)
                return std::unexpected(left.error());
            const auto right = Operand(function, instruction.operands[1]);
            if (!right)
                return std::unexpected(right.error());
            Push(instruction,
                 Instructions::Compare(predicate->floating ? InstructionId::FCmp : InstructionId::ICmp,
                                       predicate->text, *left, *right));
            return {};
        }
        case IL::Op::Bitcast:
        {
            const auto value = Operand(function, instruction.operands[0]);
            if (!value)
                return std::unexpected(value.error());
            const TypeId target = MapType(m_module, function.values.at(instruction.results[0]).type);
            Push(instruction, Instructions::Convert(InstructionId::BitCast, target, *value));
            return {};
        }
        case IL::Op::Convert:
        {
            const auto value = Operand(function, instruction.operands[0]);
            if (!value)
                return std::unexpected(value.error());

            // A conversion to the type the value already has is not an instruction:
            // LLVM refuses a cast that does not change the type, and DXIL refuses
            // the module. The result is the operand.
            if (instruction.results.size() == 1 && MapType(m_module, function.values.at(instruction.results[0]).type) ==
                                                       value->type)
            {
                (void)m_values.emplace(instruction.results[0], *value);
                return {};
            }

            InstructionId id = InstructionId::BitCast;
            switch (static_cast<IL::ConvertOp>(instruction.subop))
            {
            case IL::ConvertOp::Trunc:
                id = InstructionId::Trunc;
                break;
            case IL::ConvertOp::ZExt:
                id = InstructionId::ZExt;
                break;
            case IL::ConvertOp::SExt:
                id = InstructionId::SExt;
                break;
            case IL::ConvertOp::FPTrunc:
                id = InstructionId::FPTrunc;
                break;
            case IL::ConvertOp::FPExt:
                id = InstructionId::FPExt;
                break;
            case IL::ConvertOp::FPToSI:
                id = InstructionId::FPToSI;
                break;
            case IL::ConvertOp::FPToUI:
                id = InstructionId::FPToUI;
                break;
            case IL::ConvertOp::SIToFP:
                id = InstructionId::SIToFP;
                break;
            case IL::ConvertOp::UIToFP:
                id = InstructionId::UIToFP;
                break;
            default:
                return std::unexpected(MakeError(
                    "SR-DXIL-013", "conversion is not modelled by the DXIL backend", 0));
            }
            const TypeId target = MapType(m_module, function.values.at(instruction.results[0]).type);
            Push(instruction, Instructions::Convert(id, target, *value));
            return {};
        }
        case IL::Op::Select:
        {
            const auto condition = Operand(function, instruction.operands[0]);
            if (!condition)
                return std::unexpected(condition.error());
            const auto whenTrue = Operand(function, instruction.operands[1]);
            if (!whenTrue)
                return std::unexpected(whenTrue.error());
            const auto whenFalse = Operand(function, instruction.operands[2]);
            if (!whenFalse)
                return std::unexpected(whenFalse.error());

            Value predicate = *condition;
            if (predicate.type != TypeId::I1)
            {
                const auto compared = Instructions::Compare(
                    InstructionId::ICmp, "ne", predicate, Value::ConstantInt(0, predicate.type));
                m_function->blocks[m_block].instructions.push_back(compared);
                predicate = compared;
            }
            Push(instruction, Instructions::Create(InstructionId::Select, predicate, *whenTrue, *whenFalse));
            return {};
        }
        case IL::Op::Phi:
        {
            // The result type is the type of the first incoming value, because the
            // phi's own result is not registered yet.
            if (instruction.incoming.empty())
                return std::unexpected(MakeError("SR-DXIL-012", "phi has no incoming value", 0));

            std::vector<Value> operands;
            TypeId resultType = TypeId::I32;
            for (std::size_t index = 0; index < instruction.incoming.size(); ++index)
            {
                const IL::PhiIncoming& incoming = instruction.incoming[index];
                const auto value = Operand(function, incoming.value);
                if (!value)
                    return std::unexpected(value.error());
                if (index == 0)
                    resultType = value->type;
                operands.push_back(*value);
                operands.push_back(Value::Label(LabelOf(incoming.block)));
            }

            auto data = std::make_shared<InstructionData>();
            data->id = InstructionId::Phi;
            data->operands = std::move(operands);
            data->resultType = resultType;
            Push(instruction, Instruction(std::move(data)));
            return {};
        }
        case IL::Op::Intrinsic:
        {
            if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::LocalStore) ||
                instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::LocalLoad))
            {
                // The groupshared array is one global and the IL names a dword slot
                // in it, so the address is a GEP and the access a load or store
                // through address space 3.
                if (instruction.operands.empty())
                    return std::unexpected(MakeError("SR-DXIL-015", "groupshared access needs an index", 0));

                const auto index = Operand(function, instruction.operands[0]);
                if (!index)
                    return std::unexpected(index.error());

                m_program.usesGroupshared = true;

                const auto address = Instructions::Create(InstructionId::Gep,
                                                          Value::Global("@groupshared", 0), *index);
                m_function->blocks[m_block].instructions.push_back(address);

                if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::LocalStore))
                {
                    const auto value = Operand(function, instruction.operands[1]);
                    if (!value)
                        return std::unexpected(value.error());
                    PushRaw(instruction, Instructions::Store(*value, address));
                    return {};
                }

                Push(instruction, Instructions::Load(TypeId::I32, address));
                return {};
            }

            if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::Barrier))
            {
                // dx.op.barrier takes a flag word, not a scope: a group-wide barrier
                // is TGSMFence plus SyncThreadGroup, and a device-scoped one adds the
                // global UAV fence instead. A counted barrier (a subset of the group)
                // has no dx.op form, so it stays refused rather than silently widened
                // to the whole group.
                const auto* payload = std::get_if<IL::BarrierPayload>(&m_module.payloads.Get(instruction.payload));
                if (payload == nullptr)
                    return std::unexpected(MakeError("SR-DXIL-008", "barrier payload is missing", 0));
                if (payload->count != 0)
                    return std::unexpected(MakeError(
                        "SR-DXIL-007", "intrinsic is not modelled: a barrier over part of the group", 0));

                std::uint32_t mode = kBarrierSyncThreadGroup;
                mode |= payload->scope == IL::MemoryScope::Device ? kBarrierUavFenceGlobal : kBarrierTgsmFence;

                PushRaw(instruction, Instructions::Call(
                                          "dx.op.barrier", TypeId::Void,
                                          Value::ConstantInt(kBarrierOpcode, TypeId::I32),
                                          Value::ConstantInt(mode, TypeId::I32)));
                return {};
            }

            if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::WaveBallot))
            {
                // dx.op.waveActiveBallot returns %dx.types.fouri32 - four words, not a
                // scalar - so the mask is its first field, read with extractvalue. The
                // callee carries no overload suffix, unlike every .i32 form.
                if (instruction.operands.empty())
                    return std::unexpected(MakeError("SR-DXIL-007", "wave.ballot needs a predicate", 0));

                const auto predicate = Operand(function, instruction.operands[0]);
                if (!predicate)
                    return std::unexpected(predicate.error());

                Value condition = *predicate;
                if (condition.type != TypeId::I1)
                {
                    const auto nonZero = Instructions::Compare(InstructionId::ICmp, "ne", condition,
                                                               Value::ConstantInt(0, condition.type));
                    m_function->blocks[m_block].instructions.push_back(nonZero);
                    condition = nonZero;
                }

                m_program.usesWaveOps = true;
                const auto ballot = Instructions::Call("dx.op.waveActiveBallot", TypeId::WaveMask,
                                                       Value::ConstantInt(kWaveActiveBallotOpcode, TypeId::I32),
                                                       condition);
                m_function->blocks[m_block].instructions.push_back(ballot);
                Push(instruction, Instructions::ExtractValue(TypeId::I32, ballot, 0));
                return {};
            }

            if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::WaveShuffle))
            {
                // dx.op.waveReadLaneAt.i32 reads one lane's value. Only an index
                // shuffle has that form: a swap or a butterfly is lane arithmetic on
                // top of the index, and the IL's payload says which one it is.
                const auto* payload = instruction.payload != IL::NoPayload
                                          ? std::get_if<IL::ShufflePayload>(&m_module.payloads.Get(instruction.payload))
                                          : nullptr;
                if (payload == nullptr || payload->mode != IL::ShuffleMode::Index)
                    return std::unexpected(MakeError(
                        "SR-DXIL-007", "intrinsic is not modelled: only an index shuffle has a DXIL form", 0));
                if (instruction.operands.size() != 2)
                    return std::unexpected(MakeError("SR-DXIL-007", "a shuffle needs a value and an index", 0));

                const auto value = Operand(function, instruction.operands[0]);
                if (!value)
                    return std::unexpected(value.error());
                const auto index = Operand(function, instruction.operands[1]);
                if (!index)
                    return std::unexpected(index.error());

                m_program.usesWaveOps = true;
                Push(instruction, Instructions::Call(
                                      "dx.op.waveReadLaneAt.i32", TypeId::I32,
                                      Value::ConstantInt(kWaveReadLaneAtOpcode, TypeId::I32), *value, *index));
                return {};
            }

            if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::WaveBroadcastFirst))
            {
                // dx.op.waveReadLaneFirst.i32 returns lane 0's value to every lane.
                if (instruction.operands.empty())
                    return std::unexpected(MakeError("SR-DXIL-007", "wave.broadcast-first needs a value", 0));

                const auto value = Operand(function, instruction.operands[0]);
                if (!value)
                    return std::unexpected(value.error());

                m_program.usesWaveOps = true;
                Push(instruction, Instructions::Call(
                                      "dx.op.waveReadLaneFirst.i32", TypeId::I32,
                                      Value::ConstantInt(kWaveReadLaneFirstOpcode, TypeId::I32), *value));
                return {};
            }

            if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::TestBufferLoad))
            {
                // The same one structured buffer at u0, read instead of written:
                // dx.op.bufferLoad.i32 takes the handle, the element index and a
                // byte offset into the element.
                if (instruction.operands.size() < 1)
                    return std::unexpected(MakeError("SR-DXIL-014", "test buffer load needs an index", 0));

                const auto offset = Operand(function, instruction.operands[0]);
                if (!offset)
                    return std::unexpected(offset.error());

                m_program.testBuffer = true;

                const auto handle = Instructions::Call(
                    "dx.op.createHandle", TypeId::Handle, Value::ConstantInt(kCreateHandleOpcode, TypeId::I32),
                    Value::ConstantInt(kResourceClassUav, TypeId::I8), Value::ConstantInt(0, TypeId::I32),
                    Value::ConstantInt(0, TypeId::I32), Value::ConstantInt(0, TypeId::I1));
                PushRaw(instruction, handle);

                Push(instruction, Instructions::Call(
                                      "dx.op.bufferLoad.i32", TypeId::I32,
                                      Value::ConstantInt(kBufferLoadOpcode, TypeId::I32), handle, *offset,
                                      Value::ConstantInt(0, TypeId::I32)));
                return {};
            }

            if (instruction.subop == static_cast<std::uint16_t>(IL::IntrinsicId::TestBufferStore))
            {
                // The test ABI binds one structured buffer at u0: the store takes
                // its handle, the element index and the value. The handle is
                // created where the store is, which is what DXIL expects.
                if (instruction.operands.size() < 2)
                    return std::unexpected(MakeError("SR-DXIL-014", "test buffer store needs an index and a value", 0));

                const auto offset = Operand(function, instruction.operands[0]);
                if (!offset)
                    return std::unexpected(offset.error());
                const auto value = Operand(function, instruction.operands[1]);
                if (!value)
                    return std::unexpected(value.error());

                m_program.testBuffer = true;

                const auto handle = Instructions::Call(
                    "dx.op.createHandle", TypeId::Handle, Value::ConstantInt(kCreateHandleOpcode, TypeId::I32),
                    Value::ConstantInt(kResourceClassUav, TypeId::I8), Value::ConstantInt(0, TypeId::I32),
                    Value::ConstantInt(0, TypeId::I32), Value::ConstantInt(0, TypeId::I1));
                PushRaw(instruction, handle);

                PushRaw(instruction, Instructions::Call(
                                          "dx.op.bufferStore.i32", TypeId::Void,
                                          Value::ConstantInt(kBufferStoreOpcode, TypeId::I32), handle, *offset,
                                          Value::ConstantInt(0, TypeId::I32), *value,
                                          Value::Undef(TypeId::I32), Value::Undef(TypeId::I32),
                                          Value::Undef(TypeId::I32), Value::ConstantInt(1, TypeId::I8)));
                return {};
            }

            if (instruction.subop != static_cast<std::uint16_t>(IL::IntrinsicId::SpecialReg) ||
                instruction.payload == IL::NoPayload)
                return std::unexpected(MakeError(
                    "SR-DXIL-007",
                    "intrinsic is not modelled: " +
                        std::string(IL::ToString(static_cast<IL::IntrinsicId>(instruction.subop))),
                    0));
            const auto* payload =
                std::get_if<IL::SpecialRegPayload>(&m_module.payloads.Get(instruction.payload));
            if (payload == nullptr)
                return std::unexpected(MakeError("SR-DXIL-008", "special register payload is missing", 0));

            std::uint32_t component = 0;
            switch (payload->id)
            {
            case IL::SpecialRegId::ThreadIdX:
                component = 0;
                break;
            case IL::SpecialRegId::ThreadIdY:
                component = 1;
                break;
            case IL::SpecialRegId::ThreadIdZ:
                component = 2;
                break;
            default:
                return std::unexpected(MakeError("SR-DXIL-009", "special register is not modelled", 0));
            }

            // A dx.op call states its opcode as the first operand, and the
            // validator reads that number rather than the callee's name:
            // threadId is opcode 93, and the component follows it.
            Push(instruction,
                 Instructions::Call("dx.op.threadId.i32",
                                    TypeId::I32,
                                    Value::ConstantInt(kThreadIdOpcode, TypeId::I32),
                                    Value::ConstantInt(component, TypeId::I32)));
            return {};
        }
        case IL::Op::Nop:
            return {};
        case IL::Op::Alloca:
        {
            // The lift form names a register slot; DXIL keeps it as an alloca, so
            // the following loads and stores address it directly and no SSA pass is
            // needed.
            const TypeId pointee = MapPointee(m_module, function.values.at(instruction.results[0]).type);
            auto data = std::make_shared<InstructionData>();
            data->id = InstructionId::Alloca;
            data->resultType = TypeId::Ptr;
            data->operands = {Value::Undef(pointee)};
            const Instruction alloca(std::move(data));
            m_function->blocks[m_block].instructions.push_back(alloca);

            Value result = alloca;
            result.pointee = pointee;
            (void)m_values.emplace(instruction.results[0], result);
            return {};
        }
        case IL::Op::Load:
        {
            const auto pointer = Operand(function, instruction.operands[0]);
            if (!pointer)
                return std::unexpected(pointer.error());
            const TypeId result = MapType(m_module, function.values.at(instruction.results[0]).type);

            // The lift form keeps a mask in a u32 slot, so a mask load reads the
            // word and compares it with zero.
            if (result == TypeId::I1 && pointer->pointee == TypeId::I32)
            {
                const auto word = Instructions::Load(TypeId::I32, *pointer);
                PushRaw(instruction, word);
                const Value zero = Value::ConstantInt(0, TypeId::I32);
                const auto mask = Instructions::Compare(InstructionId::ICmp, "ne", word, zero);
                Push(instruction, mask);
                return {};
            }

            Push(instruction, Instructions::Load(result, *pointer));
            return {};
        }
        case IL::Op::Store:
        {
            // The IL store names the pointer first, then the value.
            const auto pointer = Operand(function, instruction.operands[0]);
            if (!pointer)
                return std::unexpected(pointer.error());
            const auto value = Operand(function, instruction.operands[1]);
            if (!value)
                return std::unexpected(value.error());

            // A mask stored into a u32 slot is widened first.
            Value stored = *value;
            if (stored.type == TypeId::I1 && pointer->pointee == TypeId::I32)
            {
                // The widening is an instruction of its own, so it has to be in the
                // block before the store names it.
                const auto widened = Instructions::Convert(InstructionId::ZExt, TypeId::I32, stored);
                m_function->blocks[m_block].instructions.push_back(widened);
                stored = widened;
            }
            Push(instruction, Instructions::Store(stored, *pointer));
            return {};
        }
        default:
            return std::unexpected(MakeError(
                "SR-DXIL-010", "IL operation is not modelled: " + std::string(IL::ToString(instruction.op)), 0));
        }
    }

    [[nodiscard]] Result<void> EmitTerminator(const IL::Function& function, const IL::Terminator& terminator)
    {
        switch (terminator.kind)
        {
        case IL::TerminatorKind::Br:
            m_function->blocks[m_block].instructions.push_back(
                Instructions::Create(InstructionId::Br, Value::Label(LabelOf(terminator.target))));
            return {};
        case IL::TerminatorKind::CondBr:
        {
            const auto condition = Operand(function, terminator.condition);
            if (!condition)
                return std::unexpected(condition.error());

            Value predicate = *condition;
            if (predicate.type != TypeId::I1)
            {
                const auto compared = Instructions::Compare(
                    InstructionId::ICmp, "ne", predicate, Value::ConstantInt(0, predicate.type));
                m_function->blocks[m_block].instructions.push_back(compared);
                predicate = compared;
            }
            m_function->blocks[m_block].instructions.push_back(Instructions::Create(
                InstructionId::CondBr,
                predicate,
                Value::Label(LabelOf(terminator.trueTarget)),
                Value::Label(LabelOf(terminator.falseTarget))));
            return {};
        }
        case IL::TerminatorKind::Ret:
            m_function->blocks[m_block].instructions.push_back(Instructions::Create(InstructionId::Ret));
            return {};
        default:
            return std::unexpected(MakeError("SR-DXIL-011", "terminator is not modelled", 0));
        }
    }

    void PushRaw(const IL::Instruction& instruction, const Instruction& emitted)
    {
        (void)instruction;
        m_function->blocks[m_block].instructions.push_back(emitted);
    }

    // The IL carries a mask in a 32-bit register, so an operation that mixes one
    // with an i32 operand widens it. LLVM refuses the mixed form and the bitcode
    // reader only says "Invalid record" when a binary operand's type does not match
    // the other one, which is how a plain `and` of a mask and an integer surfaced.
    Value Widen(const Value& value, TypeId type)
    {
        if (value.type == type || type == TypeId::Void)
            return value;
        if (type == TypeId::I32 && value.type == TypeId::I1)
        {
            const auto widened = Instructions::Convert(InstructionId::ZExt, TypeId::I32, value);
            m_function->blocks[m_block].instructions.push_back(widened);
            return widened;
        }
        return value;
    }

    void Push(const IL::Instruction& instruction, const Instruction& emitted)
    {
        m_function->blocks[m_block].instructions.push_back(emitted);
        if (!instruction.results.empty())
            (void)m_values.emplace(instruction.results[0], emitted);
    }

    const IL::Module& m_module;
    Program m_program;
    Function* m_function = nullptr;
    std::size_t m_block = 0;
    std::map<IL::ValueId, Value> m_values;
};

} // namespace

Result<std::string> LowerToText(const IL::Module& module)
{
    auto program = Lowering(module).Build();
    if (!program)
        return std::unexpected(program.error());
    return program->Print();
}

Result<std::vector<std::uint8_t>> LowerToContainer(const IL::Module& module, const ContainerOptions& options)
{
    // The shader model is a declaration: it says which DXIL the module may use.
    // The mapping is the one DXIL documents, 6.0 -> 1.0 through 6.8 -> 1.8, and a
    // model outside it is refused rather than clamped, because clamping would
    // claim a module is older than its metadata says.
    if (options.shaderModel < 60 || options.shaderModel > 68)
        return std::unexpected(MakeError("SR-DXIL-020",
                                         "shader model " + std::to_string(options.shaderModel) +
                                             " is outside the supported range 60..68",
                                         0));

    if (!options.compute)
        return std::unexpected(
            MakeError("SR-DXIL-001", "the DXIL backend lowers compute shaders only", 0));

    auto program = Lowering(module).Build();
    if (!program)
        return std::unexpected(program.error());

    program->entryPoint = options.entry;
    // The metadata names the entry function by value and by string, and the
    // validator checks that string against the function's own name, so the two
    // have to be the same.
    if (!program->functions.empty())
        program->functions.front()->name = options.entry;
    program->shaderModelMajor = 6;
    program->shaderModelMinor = options.shaderModel - 60;
    program->shaderKind = 5;

    return AssembleContainer(*program);
}

} // namespace SR::Backend::DXIL
