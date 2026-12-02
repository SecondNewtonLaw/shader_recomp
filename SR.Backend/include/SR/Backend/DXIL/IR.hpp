#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A small DXIL IR: a program owns functions, a function owns blocks, a block owns
// instructions, and an instruction is built with a variadic Create that takes the
// operands in source order.
//
//   auto* function = program.AddFunction();
//   function->instructions.push_back(DXIL::Instructions::Create(DXIL::InstructionId::Add, a, b));
//
// An instruction is a handle to shared data, so pushing it into a block keeps any
// operand that already names it valid. Values are typed, because LLVM IR text
// states the type of every use.
namespace SR::Backend::DXIL {

enum class TypeId : std::uint8_t
{
    Void,
    I1,
    I8,
    I16,
    I32,
    I64,
    F32,
    F64,
    // An opaque pointer. `pointee` on a Value names what it addresses, which is
    // what alloca and load state.
    Ptr,
    // The value dx.op.createHandle returns: DXIL's named handle struct.
    Handle,
    // The element type the bound buffer is declared over, which the resource
    // metadata names.
    Buffer,
    // A pointer into the groupshared array, which lives in address space 3.
    SharedSlot,
    // The aggregates some dx.op calls return instead of a scalar: %dx.types.fouri32
    // for a wave mask and %dx.types.ResRet.i32 for a buffer load.
    WaveMask,
    ResRetI32,
};

enum class InstructionId : std::uint16_t
{
    // Terminators.
    Ret,
    Br,
    CondBr,
    Unreachable,
    // Binary operators.
    Add,
    Sub,
    Mul,
    UDiv,
    SDiv,
    URem,
    SRem,
    FAdd,
    FSub,
    FMul,
    FDiv,
    FRem,
    And,
    Or,
    Xor,
    Shl,
    LShr,
    AShr,
    // Memory.
    Alloca,
    Load,
    Store,
    // Conversion.
    BitCast,
    Trunc,
    ZExt,
    SExt,
    FPToUI,
    FPToSI,
    UIToFP,
    SIToFP,
    FPTrunc,
    FPExt,
    Neg,
    // Comparison, selection and control.
    ICmp,
    FCmp,
    Select,
    Phi,
    Call,
    // An address into the groupshared array: a base pointer and an element index.
    Gep,
    // One field of a dx.op aggregate (code 26, EXTRACTVAL).
    ExtractValue,
};

struct InstructionData;

// One operand of an instruction, or the result of one.
class Value
{
public:
    Value() = default;

    [[nodiscard]] static Value ConstantInt(std::uint64_t bits, TypeId type);
    [[nodiscard]] static Value ConstantFloat(double value, TypeId type);
    [[nodiscard]] static Value Undef(TypeId type);
    [[nodiscard]] static Value Label(std::string name);
    [[nodiscard]] static Value Named(std::string name, TypeId type);

    // A reference to the module-level global at `index`, whose storage the module
    // declares in address space 3.
    [[nodiscard]] static Value Global(std::string globalName, std::uint32_t index)
    {
        Value value;
        value.type = TypeId::SharedSlot;
        value.isGlobal = true;
        value.globalIndex = index;
        value.pointee = TypeId::I32;
        value.name = std::move(globalName);
        return value;
    }

    TypeId type = TypeId::Void;
    bool isLabel = false;
    bool isUndef = false;
    bool isFloat = false;
    std::uint64_t intBits = 0;
    double floatValue = 0.0;
    TypeId pointee = TypeId::Void; // for TypeId::Ptr
    std::string name; // label or argument name
    // A reference to a module-level global. The writer resolves it to the value id
    // the global was given, which is what a GEP or a load names.
    bool isGlobal = false;
    std::uint32_t globalIndex = 0;
    std::shared_ptr<const InstructionData> instruction;
};

// A predicate for ICmp/FCmp, or the callee name for Call.
struct InstructionData
{
    InstructionId id = InstructionId::Unreachable;
    std::vector<Value> operands;
    TypeId resultType = TypeId::Void;
    std::string extra;
};

class Instruction
{
public:
    Instruction() = default;
    explicit Instruction(std::shared_ptr<InstructionData> data) : m_data(std::move(data)) {}

    [[nodiscard]] InstructionData& Data() const { return *m_data; }
    [[nodiscard]] bool Valid() const { return m_data != nullptr; }

    // An instruction used as an operand names its own result.
    operator Value() const
    {
        Value value;
        value.type = m_data->resultType;
        value.instruction = m_data;
        return value;
    }

private:
    std::shared_ptr<InstructionData> m_data;
};

struct Instructions
{
    // Build an instruction from its opcode and operands. The result type follows
    // the operands where it can (a comparison is i1, a phi or select takes its
    // value's type), and the caller states it for a call.
    template <typename... Args>
    static Instruction Create(InstructionId id, Args&&... args)
    {
        auto data = std::make_shared<InstructionData>();
        data->id = id;
        (data->operands.push_back(ToValue(std::forward<Args>(args))), ...);
        data->resultType = ResultTypeOf(*data);
        return Instruction(std::move(data));
    }

    // A call names its callee and states its result type.
    template <typename... Args>
    static Instruction Call(std::string callee, TypeId result, Args&&... args)
    {
        auto data = std::make_shared<InstructionData>();
        data->id = InstructionId::Call;
        data->extra = std::move(callee);
        data->resultType = result;
        (data->operands.push_back(ToValue(std::forward<Args>(args))), ...);
        return Instruction(std::move(data));
    }

    // One field of an aggregate. The field's type is stated because the aggregate's
    // field types are not visible from the value alone.
    [[nodiscard]] static Instruction ExtractValue(TypeId result, Value aggregate, std::uint64_t index)
    {
        auto data = std::make_shared<InstructionData>();
        data->id = InstructionId::ExtractValue;
        data->resultType = result;
        data->operands.push_back(std::move(aggregate));
        data->operands.push_back(Value::ConstantInt(index, TypeId::I32));
        return Instruction(std::move(data));
    }

    // A conversion states its target type.
    [[nodiscard]] static Instruction Convert(InstructionId id, TypeId target, Value value)
    {
        auto data = std::make_shared<InstructionData>();
        data->id = id;
        data->resultType = target;
        data->operands = {std::move(value)};
        return Instruction(std::move(data));
    }

    // A load states the type it reads; the pointer is opaque.
    [[nodiscard]] static Instruction Load(TypeId result, Value pointer)
    {
        auto data = std::make_shared<InstructionData>();
        data->id = InstructionId::Load;
        data->resultType = result;
        data->operands = {std::move(pointer)};
        return Instruction(std::move(data));
    }

    [[nodiscard]] static Instruction Store(Value value, Value pointer)
    {
        auto data = std::make_shared<InstructionData>();
        data->id = InstructionId::Store;
        data->resultType = TypeId::Void;
        data->operands = {std::move(value), std::move(pointer)};
        return Instruction(std::move(data));
    }

    // The predicate of a comparison: "eq", "ult", "ogt", ...
    template <typename... Args>
    static Instruction Compare(InstructionId id, std::string predicate, Args&&... args)
    {
        auto data = std::make_shared<InstructionData>();
        data->id = id;
        data->extra = std::move(predicate);
        data->resultType = TypeId::I1;
        (data->operands.push_back(ToValue(std::forward<Args>(args))), ...);
        return Instruction(std::move(data));
    }

    [[nodiscard]] static TypeId ResultTypeOf(const InstructionData& data);
    [[nodiscard]] static Value ToValue(const Value& value) { return value; }
    [[nodiscard]] static Value ToValue(const Instruction& instruction) { return instruction; }
    [[nodiscard]] static Value ToValue(const char* label) { return Value::Label(label); }
    [[nodiscard]] static Value ToValue(std::string label) { return Value::Label(std::move(label)); }
    [[nodiscard]] static Value ToValue(std::uint32_t bits) { return Value::ConstantInt(bits, TypeId::I32); }
    [[nodiscard]] static Value ToValue(std::int32_t bits)
    {
        return Value::ConstantInt(static_cast<std::uint32_t>(bits), TypeId::I32);
    }
    [[nodiscard]] static Value ToValue(std::uint64_t bits) { return Value::ConstantInt(bits, TypeId::I64); }
    [[nodiscard]] static Value ToValue(float value) { return Value::ConstantFloat(value, TypeId::F32); }
    [[nodiscard]] static Value ToValue(double value) { return Value::ConstantFloat(value, TypeId::F64); }
};

struct Block
{
    std::string name;
    std::vector<Instruction> instructions;
};

class Function
{
public:
    // The entry block is built in the initialiser list: `instructions` below binds
    // its list, and members initialise in declaration order, so the block has to
    // exist before that reference is bound.
    Function(std::string functionName, TypeId returns)
        : name(std::move(functionName)), returnType(returns), blocks{Block{"entry", {}}}
    {
    }

    [[nodiscard]] Block& AddBlock(std::string blockName)
    {
        blocks.push_back(Block{std::move(blockName), {}});
        return blocks.back();
    }

    std::string name;
    TypeId returnType = TypeId::Void;
    // A deque, not a vector: `instructions` names the entry block's list, and a
    // vector would move it when a later block is added.
    std::deque<Block> blocks;
    // The entry block's instruction list, which is what most functions need.
    std::vector<Instruction>& instructions = blocks.front().instructions;
    Function(const Function&) = delete;
    Function& operator=(const Function&) = delete;
};

class Program
{
public:
    [[nodiscard]] Function* AddFunction(std::string name = "main", TypeId returns = TypeId::Void);

    // The target triple the module declares. dxil.dll only recognises the
    // dxil-ms-dx form, so the stage and the model are stated by !dx.shaderModel.
    [[nodiscard]] std::string Triple() const;

    // LLVM IR text with the DXIL metadata a compute shader needs.
    [[nodiscard]] std::string Print() const;

    std::vector<std::unique_ptr<Function>> functions;

    // The entry point a container names, and the shader model the module declares.
    std::string entryPoint = "main";
    std::uint32_t shaderModelMajor = 6;
    std::uint32_t shaderModelMinor = 0;
    // DXIL's entry kind: 0 pixel, 1 vertex, 5 compute.
    std::uint32_t shaderKind = 5;
    // The thread group size the entry point declares, which the metadata and the
    // pipeline state validation record both state.
    std::array<std::uint32_t, 3> workgroupSize = {1, 1, 1};
    // Whether the module binds the test ABI's buffer, which the resource metadata
    // and the pipeline state validation record both describe.
    bool testBuffer = false;
    // Whether the module touches the groupshared array: one global in address
    // space 3, whose storage the runtime sizes.
    bool usesGroupshared = false;
    // How many dwords that array holds.
    std::uint32_t groupsharedDwords = 1024;
    // Whether the module does 64-bit integer arithmetic, which the validator
    // derives from the module and requires the flags and the feature part to state.
    bool usesInt64 = false;
    // Whether the module does double-precision arithmetic, which the validator
    // derives from the module and requires the flags and the feature part to state.
    bool usesFloat64 = false;
    // Whether the module uses wave operations, which the validator derives from the
    // module and requires the flags and the feature part to state.
    bool usesWaveOps = false;
};

[[nodiscard]] std::string_view TypeName(TypeId type);

} // namespace SR::Backend::DXIL
