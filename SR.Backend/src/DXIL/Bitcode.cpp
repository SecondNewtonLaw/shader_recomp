#include "SR/Backend/DXIL/Bitcode.hpp"

#include "Bitstream.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The bitstream layout and the record codes below are LLVM 3.7's, because that is
// the dialect a DXIL container carries: module version 1 (relative value ids), a
// type block with typed pointers, and no opaque-pointer type. Every record is
// emitted as UNABBREV_RECORD, so no abbreviation table has to be reproduced.

namespace SR::Backend::DXIL {
namespace {

// ---------------------------------------------------------------------- stream

// The validator version the module declares. It is the minor of dx.valver, and it
// has to be old enough for the validators in circulation (1.9 is the newest seen
// here) and new enough for the pipeline state validation record we emit, which
// grew with the third revision.
constexpr std::uint32_t mdValidatorMinor = 9;

// Shader flags, from DxilShaderFlags.h. The validator computes these from the
// module and refuses a mismatch, so the emitter states what it emitted:
// kEnableRawAndStructuredBuffers (bit 4) when the test ABI's buffer is bound, and
// the raw m_bInt64Ops bit (bit 20) when the module does 64-bit integer arithmetic.
constexpr std::uint64_t kFlagRawAndStructuredBuffers = 0x10ull;

// The address space groupshared storage lives in.
constexpr unsigned kGroupsharedSpace = 3;
// Linkage code for an internal global. The bitcode encoding is not the
// GlobalValue enum: getDecodedLinkage in BitcodeReader.cpp maps 3 to internal and
// 7 to external weak, which is what this was, so the global was read as a weak
// declaration rather than storage the module owns.
constexpr unsigned kLinkageInternal = 3;
constexpr std::uint64_t kFlagInt64Ops = 0x100000ull;
// kEnableDoublePrecision (DxilConstants.h, bit 2).
constexpr std::uint64_t kFlagDoublePrecision = 0x4ull;
// m_bWaveOps (bit 19 of the raw flag word).
constexpr std::uint64_t kFlagWaveOps = 0x80000ull;


// ------------------------------------------------------------------ block ids

enum : unsigned
{
    kModuleBlock = 8,
    kConstantsBlock = 11,
    kFunctionBlock = 12,
    kValueSymtabBlock = 14,
    kMetadataBlock = 15,
    kTypeBlock = 17,
};

enum : unsigned
{
    kModuleCodeVersion = 1,
    kModuleCodeTriple = 2,
    kModuleCodeDataLayout = 3,
    kModuleCodeGlobalVar = 7,
    kModuleCodeFunction = 8,
};

enum : unsigned
{
    kTypeCodeNumEntry = 1,
    kTypeCodeVoid = 2,
    kTypeCodeFloat = 3,
    kTypeCodeDouble = 4,
    kTypeCodeInteger = 7,
    kTypeCodePointer = 8,
    kTypeCodeArray = 11,
    kTypeCodeStructName = 19,
    kTypeCodeStructNamed = 20,
    kTypeCodeFunction = 21,
};

enum : unsigned
{
    kCstSetType = 1,
    kCstNull = 2,
    kCstUndef = 3,
    kCstInteger = 4,
    kCstFloat = 6,
};

enum : unsigned
{
    kFuncDeclareBlocks = 1,
    kFuncBinop = 2,
    kFuncCast = 3,
    kFuncVSelect = 29,
    kFuncRet = 10,
    kFuncBr = 11,
    kFuncUnreachable = 15,
    kFuncPhi = 16,
    kFuncAlloca = 19,
    kFuncLoad = 20,
    kFuncCmp2 = 28,
    kFuncExtractVal = 26,
    kFuncGep = 43,
    kFuncCall = 34,
    kFuncStore = 44,
};

enum : unsigned
{
    kMdString = 1,
    kMdValue = 2,
    kMdNode = 3,
    kMdName = 4,
    kMdNamedNode = 10,
};

enum : unsigned
{
    kVstEntry = 1,
};

// Cast opcodes.
enum : unsigned
{
    kCastTrunc = 0,
    kCastZExt = 1,
    kCastSExt = 2,
    kCastFPToUI = 3,
    kCastFPToSI = 4,
    kCastUIToFP = 5,
    kCastSIToFP = 6,
    kCastFPTrunc = 7,
    kCastFPExt = 8,
    kCastBitCast = 11,
};

// Binary opcodes. FDiv shares SDiv's encoding and FRem shares SRem's, because the
// operation is read back from the operand type.
enum : unsigned
{
    kBinopAdd = 0,
    kBinopSub = 1,
    kBinopMul = 2,
    kBinopUDiv = 3,
    kBinopSDiv = 4,
    kBinopURem = 5,
    kBinopSRem = 6,
    kBinopShl = 7,
    kBinopLShr = 8,
    kBinopAShr = 9,
    kBinopAnd = 10,
    kBinopOr = 11,
    kBinopXor = 12,
};

// ---------------------------------------------------------------------- types

enum class TypeKind : std::uint8_t
{
    Void,
    Integer,
    Float,
    Double,
    Pointer,
    Function,
    // A named struct: DXIL names its handle type and the element type of a
    // structured buffer, and the resource metadata refers to both.
    Struct,
    // The groupshared array: [count x element].
    Array,
};

struct Type
{
    TypeKind kind = TypeKind::Void;
    unsigned width = 0;                 // Integer
    unsigned pointee = 0;               // Pointer
    unsigned space = 0;                 // Pointer address space
    unsigned element = 0;               // Array element
    unsigned count = 0;                 // Array length
    unsigned returns = 0;               // Function
    std::vector<unsigned> parameters;   // Function
    std::string name;                   // Struct
    std::vector<unsigned> fields;       // Struct

    friend bool operator==(const Type& left, const Type& right)
    {
        return left.kind == right.kind && left.width == right.width && left.pointee == right.pointee &&
               left.space == right.space && left.element == right.element && left.count == right.count &&
               left.returns == right.returns && left.parameters == right.parameters && left.name == right.name &&
               left.fields == right.fields;
    }
};

class TypeTable
{
public:
    unsigned Add(Type type)
    {
        for (std::size_t index = 0; index < m_types.size(); ++index)
        {
            if (m_types[index] == type)
                return static_cast<unsigned>(index);
        }
        m_types.push_back(std::move(type));
        return static_cast<unsigned>(m_types.size() - 1);
    }

    unsigned Scalar(TypeId id)
    {
        Type type;
        switch (id)
        {
        case TypeId::Void:
            type.kind = TypeKind::Void;
            break;
        case TypeId::I1:
            type.kind = TypeKind::Integer;
            type.width = 1;
            break;
        case TypeId::I8:
            type.kind = TypeKind::Integer;
            type.width = 8;
            break;
        case TypeId::I16:
            type.kind = TypeKind::Integer;
            type.width = 16;
            break;
        case TypeId::I32:
            type.kind = TypeKind::Integer;
            type.width = 32;
            break;
        case TypeId::I64:
            type.kind = TypeKind::Integer;
            type.width = 64;
            break;
        case TypeId::F32:
            type.kind = TypeKind::Float;
            break;
        case TypeId::F64:
            type.kind = TypeKind::Double;
            break;
        case TypeId::Ptr:
            // A pointer without a stated pointee is never produced by the
            // lowering; i8 keeps the table total.
            return Pointer(Scalar(TypeId::I8));
        case TypeId::Handle:
            // The value dx.op.createHandle returns; DXIL spells it as a named
            // struct holding a pointer.
            return Struct("dx.types.Handle", {Pointer(Scalar(TypeId::I8))});
        case TypeId::Buffer:
            // The element type the test ABI's buffer is declared over.
            return Struct("class.RWStructuredBuffer<unsigned int>", {Scalar(TypeId::I32)});
        case TypeId::SharedSlot:
            // A pointer into the groupshared array, which is address space 3.
            return Pointer(Scalar(TypeId::I32), kGroupsharedSpace);
        case TypeId::WaveMask:
            return Struct("dx.types.fouri32",
                          {Scalar(TypeId::I32), Scalar(TypeId::I32), Scalar(TypeId::I32), Scalar(TypeId::I32)});
        case TypeId::ResRetI32:
            return Struct("dx.types.ResRet.i32", {Scalar(TypeId::I32), Scalar(TypeId::I32), Scalar(TypeId::I32),
                                                   Scalar(TypeId::I32), Scalar(TypeId::I32)});
        }
        return Add(std::move(type));
    }

    unsigned Struct(std::string name, std::vector<unsigned> fields)
    {
        Type type;
        type.kind = TypeKind::Struct;
        type.name = std::move(name);
        type.fields = std::move(fields);
        return Add(std::move(type));
    }

    unsigned Pointer(unsigned pointee, unsigned space = 0)
    {
        Type type;
        type.kind = TypeKind::Pointer;
        type.pointee = pointee;
        type.space = space;
        return Add(std::move(type));
    }

    unsigned Array(unsigned element, unsigned count)
    {
        Type type;
        type.kind = TypeKind::Array;
        type.element = element;
        type.count = count;
        return Add(std::move(type));
    }

    unsigned Function(unsigned returns, std::vector<unsigned> parameters)
    {
        Type type;
        type.kind = TypeKind::Function;
        type.returns = returns;
        type.parameters = std::move(parameters);
        return Add(std::move(type));
    }

    [[nodiscard]] const std::vector<Type>& Types() const { return m_types; }

private:
    std::vector<Type> m_types;
};

// ------------------------------------------------------------------ constants

enum class ConstantKind : std::uint8_t
{
    Null,
    Undef,
    Integer,
    Float,
};

struct Constant
{
    unsigned type = 0;
    ConstantKind kind = ConstantKind::Null;
    std::uint64_t bits = 0;
    unsigned valueId = 0;
};

// ------------------------------------------------------------------- metadata

struct Metadata
{
    enum class Kind : std::uint8_t
    {
        String,
        Value,
        Node,
    };

    Kind kind = Kind::Node;
    std::string text;
    unsigned type = 0;
    unsigned valueId = 0;
    std::vector<unsigned> operands; // Node: metadata ids, 0 means null
};

std::uint32_t Log2(std::uint32_t value)
{
    std::uint32_t shift = 0;
    while (value > 1)
    {
        value >>= 1;
        ++shift;
    }
    return shift;
}

// -------------------------------------------------------------------- lowering

class ModuleWriter
{
public:
    explicit ModuleWriter(const Program& program) : m_program(program) {}

    std::vector<std::uint8_t> Run()
    {
        Collect();
        EmitModule();
        return m_stream.Take();
    }

private:
    struct FunctionEntry
    {
        std::string name;
        unsigned type = 0;
        const Function* body = nullptr;
        unsigned valueId = 0;
        unsigned pointerType = 0;
    };

    // ---------------------------------------------------------------- collect

    void Collect()
    {
        // Type 0 is void: the reader builds its table in the order written, and
        // every writer before this one has put void first.
        m_types.Scalar(TypeId::Void);

        for (const auto& function : m_program.functions)
        {
            for (const Block& block : function->blocks)
            {
                for (const Instruction& instruction : block.instructions)
                {
                    const InstructionData& data = instruction.Data();
                    if (data.id == InstructionId::Call)
                        DeclareCallee(data);
                }
            }
        }

        for (const auto& function : m_program.functions)
        {
            FunctionEntry entry;
            entry.name = function->name;
            entry.body = function.get();
            std::vector<unsigned> parameters;
            entry.type = m_types.Function(m_types.Scalar(function->returnType), std::move(parameters));
            entry.pointerType = m_types.Pointer(entry.type);
            m_functions.push_back(std::move(entry));
        }

        // Every operand the bodies name, in emission order, so the constant block
        // can be written before the bodies that refer to it.
        for (const auto& function : m_program.functions)
        {
            for (const Block& block : function->blocks)
            {
                for (const Instruction& instruction : block.instructions)
                {
                    const InstructionData& data = instruction.Data();
                    for (const Value& operand : data.operands)
                    {
                        if (!operand.instruction && !operand.isLabel)
                            AddConstant(operand);
                    }
                }
            }
        }

        // The metadata needs its own constants.
        AddConstant(Value::ConstantInt(0, TypeId::I32));
        AddConstant(Value::ConstantInt(1, TypeId::I32));
        AddConstant(Value::ConstantInt(4, TypeId::I32));
        AddConstant(Value::ConstantInt(6, TypeId::I32));
        AddConstant(Value::ConstantInt(m_program.shaderModelMinor, TypeId::I32));
        AddConstant(Value::ConstantInt(mdValidatorMinor, TypeId::I32));

        m_flags = (m_program.testBuffer ? kFlagRawAndStructuredBuffers : 0ull) |
                  (m_program.usesInt64 ? kFlagInt64Ops : 0ull) |
                  (m_program.usesFloat64 ? kFlagDoublePrecision : 0ull) |
                  (m_program.usesWaveOps ? kFlagWaveOps : 0ull);

        if (m_flags != 0)
            AddConstant(Value::ConstantInt(m_flags, TypeId::I64));

        if (m_program.testBuffer)
        {
            AddConstant(Value::ConstantInt(12, TypeId::I32)); // structured buffer
            // The metadata names the resource's element type as an `undef` of a
            // pointer to it, so that type has to exist in the table and so does a
            // constant carrying it.
            const unsigned bufferPointer = m_types.Pointer(m_types.Scalar(TypeId::Buffer));
            bool present = false;
            for (const Constant& constant : m_constants)
                present = present || constant.type == bufferPointer;
            if (!present)
            {
                Constant constant;
                constant.type = bufferPointer;
                constant.kind = ConstantKind::Undef;
                m_constants.push_back(constant);
            }
        }
        // The metadata names the thread group size, so its values have to exist in
        // the pool before the metadata is built.
        for (const std::uint32_t extent : m_program.workgroupSize)
            AddConstant(Value::ConstantInt(extent, TypeId::I32));

        if (m_program.usesGroupshared)
        {
            // One global of [dwords x i32] in address space 3, initialized with
            // undef: the runtime sizes the storage, the module only names it.
            m_hasGlobal = true;
            m_globalArrayType = m_types.Array(m_types.Scalar(TypeId::I32), m_program.groupsharedDwords);
            Constant initializer;
            initializer.type = m_globalArrayType;
            initializer.kind = ConstantKind::Undef;
            m_constants.push_back(initializer);
        }

        // Value ids follow the order the reader appends them: the global, then the
        // functions, then the constants.
        unsigned next = 0;
        if (m_hasGlobal)
            ++next;
        for (FunctionEntry& entry : m_functions)
            entry.valueId = next++;
        for (Constant& constant : m_constants)
            constant.valueId = next++;
        for (const Constant& constant : m_constants)
        {
            if (m_hasGlobal && constant.type == m_globalArrayType)
                m_globalInit = constant.valueId;
        }
        m_instructionBase = next;

        // The type block states how many types it holds, and the writer resolves
        // types lazily, so every type the module will name has to exist before that
        // count is written. A float reached only by a bitcast was added while the
        // instructions were being emitted, which put its id past the count: the
        // reader answered "Invalid record" for the cast that named it.
        for (const auto& function : m_program.functions)
        {
            for (const Block& block : function->blocks)
            {
                for (const Instruction& instruction : block.instructions)
                {
                    const InstructionData& data = instruction.Data();
                    (void)TypeIndexOf(data.resultType);
                    for (const Value& operand : data.operands)
                        (void)TypeIndexOf(operand);
                }
            }
        }

        BuildMetadata();
    }

    void DeclareCallee(const InstructionData& data)
    {
        if (m_functionIndex.count(data.extra) != 0)
            return;

        std::vector<unsigned> parameters;
        for (const Value& operand : data.operands)
            parameters.push_back(TypeIndexOf(operand));

        FunctionEntry entry;
        entry.name = data.extra;
        entry.type = m_types.Function(m_types.Scalar(data.resultType), std::move(parameters));
        entry.pointerType = m_types.Pointer(entry.type);
        m_functionIndex.emplace(entry.name, m_functions.size());
        m_functions.push_back(std::move(entry));
    }

    unsigned TypeIndexOf(const Value& value)
    {
        if (value.type == TypeId::Ptr)
            return m_types.Pointer(TypeIndexOf(value.pointee));
        return m_types.Scalar(value.type);
    }

    unsigned TypeIndexOf(TypeId id)
    {
        if (id == TypeId::Ptr)
            return m_types.Pointer(m_types.Scalar(TypeId::I8));
        return m_types.Scalar(id);
    }

    void AddConstant(const Value& value)
    {
        Constant constant;
        constant.type = TypeIndexOf(value);
        if (value.isUndef)
            constant.kind = ConstantKind::Undef;
        else if (value.isFloat)
        {
            constant.kind = ConstantKind::Float;
            if (value.type == TypeId::F32)
            {
                const float narrowed = static_cast<float>(value.floatValue);
                std::uint32_t bits = 0;
                std::memcpy(&bits, &narrowed, sizeof(bits));
                constant.bits = bits;
            }
            else
            {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &value.floatValue, sizeof(bits));
                constant.bits = bits;
            }
        }
        else if ((value.intBits & MaskFor(value.type)) == 0)
            constant.kind = ConstantKind::Null;
        else
        {
            constant.kind = ConstantKind::Integer;
            constant.bits = value.intBits & MaskFor(value.type);
        }

        for (const Constant& existing : m_constants)
        {
            if (existing.type == constant.type && existing.kind == constant.kind && existing.bits == constant.bits)
                return;
        }
        m_constants.push_back(constant);
    }

    static std::uint64_t MaskFor(TypeId id)
    {
        switch (id)
        {
        case TypeId::I1:
            return 1ull;
        case TypeId::I8:
            return 0xFFull;
        case TypeId::I16:
            return 0xFFFFull;
        case TypeId::I32:
            return 0xFFFFFFFFull;
        default:
            return ~0ull;
        }
    }

    [[nodiscard]] unsigned ConstantId(const Value& value)
    {
        Constant probe;
        probe.type = TypeIndexOf(value);
        if (value.isUndef)
            probe.kind = ConstantKind::Undef;
        else if (value.isFloat)
        {
            probe.kind = ConstantKind::Float;
            if (value.type == TypeId::F32)
            {
                const float narrowed = static_cast<float>(value.floatValue);
                std::uint32_t bits = 0;
                std::memcpy(&bits, &narrowed, sizeof(bits));
                probe.bits = bits;
            }
            else
            {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &value.floatValue, sizeof(bits));
                probe.bits = bits;
            }
        }
        else if ((value.intBits & MaskFor(value.type)) == 0)
            probe.kind = ConstantKind::Null;
        else
        {
            probe.kind = ConstantKind::Integer;
            probe.bits = value.intBits & MaskFor(value.type);
        }

        for (const Constant& existing : m_constants)
        {
            if (existing.type == probe.type && existing.kind == probe.kind && existing.bits == probe.bits)
                return existing.valueId;
        }
        return 0;
    }

    // --------------------------------------------------------------- metadata

    unsigned AddString(std::string text)
    {
        Metadata metadata;
        metadata.kind = Metadata::Kind::String;
        metadata.text = std::move(text);
        m_metadata.push_back(std::move(metadata));
        return static_cast<unsigned>(m_metadata.size() - 1);
    }

    unsigned AddValue(TypeId type, const Value& value)
    {
        Metadata metadata;
        metadata.kind = Metadata::Kind::Value;
        metadata.type = TypeIndexOf(type);
        metadata.valueId = ConstantId(value);
        m_metadata.push_back(std::move(metadata));
        return static_cast<unsigned>(m_metadata.size() - 1);
    }

    unsigned AddNode(std::vector<unsigned> operands)
    {
        Metadata metadata;
        metadata.kind = Metadata::Kind::Node;
        metadata.operands = std::move(operands);
        m_metadata.push_back(std::move(metadata));
        return static_cast<unsigned>(m_metadata.size() - 1);
    }

    // A node operand is the metadata id plus one, so that zero can mean null.
    static unsigned Operand(unsigned id) { return id + 1; }

    void BuildMetadata()
    {
        const Value one = Value::ConstantInt(1, TypeId::I32);
        const Value four = Value::ConstantInt(4, TypeId::I32);
        const Value six = Value::ConstantInt(6, TypeId::I32);
        const Value minor = Value::ConstantInt(m_program.shaderModelMinor, TypeId::I32);

        const unsigned mdSix = AddValue(TypeId::I32, six);
        const unsigned mdMinor = AddValue(TypeId::I32, minor);
        const unsigned mdStage = AddString(StageName());
        const unsigned mdShaderModel = AddNode({Operand(mdStage), Operand(mdSix), Operand(mdMinor)});

        const unsigned mdOne = AddValue(TypeId::I32, one);
        // dx.version follows the shader model; dx.valver states the validator the
        // module needs. They are separate: the validator picks the pipeline state
        // validation record's shape from the validator version, so declaring 1.0
        // would demand the older, smaller record.
        const unsigned mdVersion = AddNode({Operand(mdOne), Operand(mdMinor)});
        const unsigned mdValver = AddNode({Operand(mdOne), Operand(mdValidatorMinor)});

        const unsigned mdFour = AddValue(TypeId::I32, four);
        // The thread group size the entry point declares, one node operand per
        // dimension.
        std::vector<unsigned> threads;
        for (const std::uint32_t extent : m_program.workgroupSize)
        {
            const unsigned value = AddValue(TypeId::I32, Value::ConstantInt(extent, TypeId::I32));
            threads.push_back(Operand(value));
        }
        const unsigned mdThreads = AddNode(std::move(threads));

        // A shader that binds a resource declares the usage flags the validator
        // derives from the module, as tag 0 of the entry point properties. The bit
        // that matters here is kEnableRawAndStructuredBuffers (0x10, DxilConstants.h)
        // together with the flag the validator reported as 0x100000.
        if (m_flags != 0)
        {
            const unsigned mdTag = AddValue(TypeId::I32, Value::ConstantInt(0, TypeId::I32));
            const unsigned mdFlags = AddValue(TypeId::I64, Value::ConstantInt(m_flags, TypeId::I64));
            const unsigned mdProperties =
                AddNode({Operand(mdTag), Operand(mdFlags), Operand(mdFour), Operand(mdThreads)});
            m_properties = mdProperties;
        }
        else
        {
            m_properties = AddNode({Operand(mdFour), Operand(mdThreads)});
        }
        const unsigned mdProperties = m_properties;

        // The entry point names the function itself, so its value id is the
        // definition's, and its type is the pointer to the function type.
        const FunctionEntry* entry = nullptr;
        for (const FunctionEntry& candidate : m_functions)
        {
            if (candidate.body != nullptr)
            {
                entry = &candidate;
                break;
            }
        }

        Metadata function;
        function.kind = Metadata::Kind::Value;
        function.type = entry ? entry->pointerType : TypeIndexOf(TypeId::Void);
        function.valueId = entry ? entry->valueId : 0;
        m_metadata.push_back(std::move(function));
        const unsigned mdEntryFunction = static_cast<unsigned>(m_metadata.size() - 1);

        // The entry point names the resources it binds. A module that writes the
        // test ABI's buffer declares one UAV at register u0.
        unsigned mdResources = 0;
        if (m_program.testBuffer)
            mdResources = BuildResources();

        const unsigned mdEntryName = AddString(m_program.entryPoint);
        const unsigned mdEntryPoint = AddNode({Operand(mdEntryFunction), Operand(mdEntryName), 0,
                                               mdResources != 0 ? Operand(mdResources) : 0,
                                               Operand(mdProperties)});

        m_namedMetadata.push_back({"dx.version", {mdVersion}});
        m_namedMetadata.push_back({"dx.valver", {mdValver}});
        m_namedMetadata.push_back({"dx.shaderModel", {mdShaderModel}});
        m_namedMetadata.push_back({"dx.entryPoints", {mdEntryPoint}});
    }

    // !dx.resources = !{srvs, uavs, cbufs, samplers}, where a uav is
    // !{rangeId, <element type>, name, space, lower, size, kind, coherent, rw, ro,
    //   !{component type, stride}}.
    unsigned BuildResources()
    {
        const unsigned mdOne = AddValue(TypeId::I32, Value::ConstantInt(1, TypeId::I32));
        const unsigned mdStride = AddValue(TypeId::I32, Value::ConstantInt(4, TypeId::I32));
        const unsigned mdType = AddNode({Operand(mdOne), Operand(mdStride)});

        const unsigned bufferPointer = m_types.Pointer(m_types.Scalar(TypeId::Buffer));
        unsigned elementType = 0;
        for (const Constant& constant : m_constants)
        {
            if (constant.type != bufferPointer)
                continue;
            Metadata entry;
            entry.kind = Metadata::Kind::Value;
            entry.type = bufferPointer;
            entry.valueId = constant.valueId;
            m_metadata.push_back(std::move(entry));
            elementType = static_cast<unsigned>(m_metadata.size() - 1);
            break;
        }

        const unsigned mdZero = AddValue(TypeId::I32, Value::ConstantInt(0, TypeId::I32));
        const unsigned mdKind = AddValue(TypeId::I32, Value::ConstantInt(12, TypeId::I32));
        const unsigned mdFalse = AddValue(TypeId::I1, Value::ConstantInt(0, TypeId::I1));
        const unsigned mdName = AddString("");

        const unsigned mdResource =
            AddNode({Operand(mdZero),            // range id
                     Operand(elementType),       // element type
                     Operand(mdName),            // name
                     Operand(mdZero),            // space
                     Operand(mdZero),            // lower bound
                     Operand(mdOne),             // size: one element per register
                     Operand(mdKind),            // structured buffer
                     Operand(mdFalse),           // globally coherent
                     Operand(mdFalse),           // read-write
                     Operand(mdFalse),           // read-only
                     Operand(mdType)});          // element layout

        const unsigned mdUavs = AddNode({Operand(mdResource)});
        return AddNode({0, Operand(mdUavs), 0, 0});
    }

    [[nodiscard]] std::string StageName() const
    {
        switch (m_program.shaderKind)
        {
        case 0:
            return "ps";
        case 1:
            return "vs";
        default:
            return "cs";
        }
    }

    // ------------------------------------------------------------------ emit

    void EmitModule()
    {
        m_stream.EnterBlock(kModuleBlock, 3);
        m_stream.Record(kModuleCodeVersion, {1});

        EmitTypes();

        m_stream.StringRecord(kModuleCodeDataLayout,
                              "e-m:e-p:32:32-i1:32-i8:32-i16:32-i32:32-i64:64-f16:32-f32:32-f64:64-n8:16:32:64");
        m_stream.StringRecord(kModuleCodeTriple, m_program.Triple());

        if (m_hasGlobal)
        {
            // GLOBALVAR: [value type, address space << 2 | 2 | isconst,
            // initializer + 1, linkage, alignment, section].
            const std::uint64_t addressSpace = (static_cast<std::uint64_t>(kGroupsharedSpace) << 2) | 2;
            m_stream.Record(kModuleCodeGlobalVar,
                            {m_globalArrayType, addressSpace, m_globalInit + 1, kLinkageInternal, 0, 0});
        }

        for (const FunctionEntry& entry : m_functions)
        {
            const std::uint64_t isDeclaration = entry.body == nullptr ? 1 : 0;
            m_stream.Record(kModuleCodeFunction,
                            {entry.type, 0, isDeclaration, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
        }

        EmitConstants();
        EmitMetadata();
        EmitSymbolTable();

        for (const FunctionEntry& entry : m_functions)
        {
            if (entry.body != nullptr)
                EmitFunctionBody(*entry.body);
        }

        m_stream.EndBlock();
    }

    void EmitTypes()
    {
        m_stream.EnterBlock(kTypeBlock, 4);
        m_stream.Record(kTypeCodeNumEntry, {m_types.Types().size()});

        for (const Type& type : m_types.Types())
        {
            switch (type.kind)
            {
            case TypeKind::Void:
                m_stream.Record(kTypeCodeVoid, {});
                break;
            case TypeKind::Integer:
                m_stream.Record(kTypeCodeInteger, {type.width});
                break;
            case TypeKind::Float:
                m_stream.Record(kTypeCodeFloat, {});
                break;
            case TypeKind::Double:
                m_stream.Record(kTypeCodeDouble, {});
                break;
            case TypeKind::Pointer:
                m_stream.Record(kTypeCodePointer, {type.pointee, type.space});
                break;
            case TypeKind::Array:
                m_stream.Record(kTypeCodeArray, {type.count, type.element});
                break;
            case TypeKind::Function:
            {
                std::vector<std::uint64_t> record{0, type.returns};
                for (const unsigned parameter : type.parameters)
                    record.push_back(parameter);
                m_stream.Record(kTypeCodeFunction, record);
                break;
            }
            case TypeKind::Struct:
            {
                // The name is a record of its own, immediately before the struct
                // that uses it.
                if (!type.name.empty())
                    m_stream.StringRecord(kTypeCodeStructName, type.name);
                std::vector<std::uint64_t> record{0}; // not packed
                for (const unsigned field : type.fields)
                    record.push_back(field);
                m_stream.Record(kTypeCodeStructNamed, record);
                break;
            }
            }
        }

        m_stream.EndBlock();
    }

    static std::int64_t SignedValue(std::uint64_t bits, std::uint32_t width)
    {
        switch (width)
        {
        case 1:
            return (bits & 1) ? -1 : 0;
        case 8:
            return static_cast<std::int8_t>(bits & 0xFF);
        case 16:
            return static_cast<std::int16_t>(bits & 0xFFFF);
        case 32:
            return static_cast<std::int32_t>(bits & 0xFFFFFFFF);
        default:
            return static_cast<std::int64_t>(bits);
        }
    }

    static std::uint64_t RotateSign(std::int64_t value)
    {
        if (value >= 0)
            return static_cast<std::uint64_t>(value) << 1;
        return ((static_cast<std::uint64_t>(-value)) << 1) | 1;
    }

    void EmitConstants()
    {
        if (m_constants.empty())
            return;

        m_stream.EnterBlock(kConstantsBlock, 4);

        unsigned currentType = ~0u;
        for (const Constant& constant : m_constants)
        {
            if (constant.type != currentType)
            {
                currentType = constant.type;
                m_stream.Record(kCstSetType, {constant.type});
            }

            switch (constant.kind)
            {
            case ConstantKind::Null:
                m_stream.Record(kCstNull, {});
                break;
            case ConstantKind::Undef:
                m_stream.Record(kCstUndef, {});
                break;
            case ConstantKind::Integer:
            {
                const Type& type = m_types.Types()[constant.type];
                m_stream.Record(kCstInteger, {RotateSign(SignedValue(constant.bits, type.width))});
                break;
            }
            case ConstantKind::Float:
                m_stream.Record(kCstFloat, {constant.bits});
                break;
            }
        }

        m_stream.EndBlock();
    }

    void EmitMetadata()
    {
        m_stream.EnterBlock(kMetadataBlock, 3);

        for (const Metadata& metadata : m_metadata)
        {
            switch (metadata.kind)
            {
            case Metadata::Kind::String:
                m_stream.StringRecord(kMdString, metadata.text);
                break;
            case Metadata::Kind::Value:
                m_stream.Record(kMdValue, {metadata.type, metadata.valueId});
                break;
            case Metadata::Kind::Node:
            {
                std::vector<std::uint64_t> record;
                for (const unsigned operand : metadata.operands)
                    record.push_back(operand);
                m_stream.Record(kMdNode, record);
                break;
            }
            }
        }

        for (const auto& [name, operands] : m_namedMetadata)
        {
            m_stream.StringRecord(kMdName, name);
            std::vector<std::uint64_t> record(operands.begin(), operands.end());
            m_stream.Record(kMdNamedNode, record);
        }

        m_stream.EndBlock();
    }

    void EmitSymbolTable()
    {
        m_stream.EnterBlock(kValueSymtabBlock, 4);
        for (const FunctionEntry& entry : m_functions)
        {
            std::vector<std::uint64_t> record{entry.valueId};
            for (const char character : entry.name)
                record.push_back(static_cast<unsigned char>(character));
            m_stream.Record(kVstEntry, record);
        }
        m_stream.EndBlock();
    }

    // ------------------------------------------------------------ the function

    unsigned BlockIndex(const Function& function, std::string_view name) const
    {
        for (std::size_t index = 0; index < function.blocks.size(); ++index)
        {
            if (function.blocks[index].name == name)
                return static_cast<unsigned>(index);
        }
        return 0;
    }

    void EmitFunctionBody(const Function& function)
    {
        m_stream.EnterBlock(kFunctionBlock, 4);
        m_stream.Record(kFuncDeclareBlocks, {function.blocks.size()});

        unsigned instructionId = m_instructionBase;
        for (const Block& block : function.blocks)
        {
            for (const Instruction& instruction : block.instructions)
            {
                EmitInstruction(function, instruction, instructionId);
                if (instruction.Data().resultType != TypeId::Void)
                    ++instructionId;
            }
        }

        m_stream.EndBlock();
    }

    unsigned InstructionValueId(const Value& value)
    {
        if (value.isGlobal)
            // A module-level global is numbered by the module, not by the pool.
            return value.globalIndex;
        if (!value.instruction)
            return ConstantId(value);
        const auto it = m_instructionIds.find(value.instruction.get());
        if (it == m_instructionIds.end())
            return 0;
        return it->second;
    }

    // A value operand is encoded relative to the instruction that names it, and a
    // forward reference also states its type.
    void PushValue(std::vector<std::uint64_t>& record, const Value& value, unsigned instructionId)
    {
        const unsigned id = InstructionValueId(value);
        record.push_back(static_cast<std::uint32_t>(instructionId - id));
        if (id >= instructionId)
            record.push_back(TypeIndexOf(value));
    }

    static unsigned AlignmentOf(const Type& type)
    {
        switch (type.kind)
        {
        case TypeKind::Integer:
            return type.width <= 8 ? 1 : type.width <= 16 ? 2 : type.width <= 32 ? 4 : 8;
        case TypeKind::Float:
            return 4;
        case TypeKind::Double:
            return 8;
        default:
            return 4;
        }
    }

    unsigned AlignmentOfValue(const Value& value)
    {
        return AlignmentOf(m_types.Types()[TypeIndexOf(value)]);
    }

    void EmitInstruction(const Function& function, const Instruction& instruction, unsigned instructionId)
    {
        const InstructionData& data = instruction.Data();
        std::vector<std::uint64_t> record;

        // The id of this instruction's own result, which the next instruction will
        // refer to.
        const bool producesValue = data.resultType != TypeId::Void;

        unsigned code = 0;
        switch (data.id)
        {
        case InstructionId::Ret:
            code = kFuncRet;
            if (!data.operands.empty())
                PushValue(record, data.operands[0], instructionId);
            break;
        case InstructionId::Br:
            code = kFuncBr;
            record.push_back(BlockIndex(function, data.operands[0].name));
            break;
        case InstructionId::CondBr:
            code = kFuncBr;
            // The record states the true target, then the false target, then the
            // condition.
            record.push_back(BlockIndex(function, data.operands[1].name));
            record.push_back(BlockIndex(function, data.operands[2].name));
            PushValue(record, data.operands[0], instructionId);
            break;
        case InstructionId::Unreachable:
            code = kFuncUnreachable;
            break;
        case InstructionId::Neg:
        {
            code = kFuncBinop;
            const Value& operand = data.operands[0];
            PushValue(record, Value::ConstantInt(0, operand.type), instructionId);
            PushValue(record, operand, instructionId);
            record.push_back(kBinopSub);
            break;
        }
        case InstructionId::Alloca:
        {
            code = kFuncAlloca;
            const Value& allocated = data.operands[0];
            record.push_back(TypeIndexOf(allocated.type));
            record.push_back(TypeIndexOf(TypeId::I32));
            // ALLOCA states its size as an absolute value id, not one relative to the
            // instruction: getFnValueByID reads Record[2] directly.
            record.push_back(ConstantId(Value::ConstantInt(1, TypeId::I32)));
            record.push_back((Log2(AlignmentOfValue(allocated)) + 1) | (1u << 6));
            break;
        }
        case InstructionId::Load:
        {
            code = kFuncLoad;
            PushValue(record, data.operands[0], instructionId);
            record.push_back(TypeIndexOf(data.resultType));
            record.push_back(Log2(AlignmentOf(m_types.Types()[TypeIndexOf(data.resultType)])) + 1);
            record.push_back(0);
            break;
        }
        case InstructionId::Store:
        {
            code = kFuncStore;
            PushValue(record, data.operands[1], instructionId);
            PushValue(record, data.operands[0], instructionId);
            record.push_back(Log2(AlignmentOfValue(data.operands[0])) + 1);
            record.push_back(0);
            break;
        }
        case InstructionId::ICmp:
        case InstructionId::FCmp:
        {
            code = kFuncCmp2;
            PushValue(record, data.operands[0], instructionId);
            PushValue(record, data.operands[1], instructionId);
            record.push_back(PredicateCode(data.id, data.extra));
            break;
        }
        case InstructionId::Select:
        {
            code = kFuncVSelect;
            PushValue(record, data.operands[1], instructionId);
            PushValue(record, data.operands[2], instructionId);
            PushValue(record, data.operands[0], instructionId);
            break;
        }
        case InstructionId::Phi:
        {
            code = kFuncPhi;
            record.push_back(TypeIndexOf(data.resultType));
            for (std::size_t index = 0; index + 1 < data.operands.size(); index += 2)
            {
                const unsigned id = InstructionValueId(data.operands[index]);
                record.push_back(RotateSign(static_cast<std::int32_t>(instructionId) -
                                            static_cast<std::int32_t>(id)));
                record.push_back(BlockIndex(function, data.operands[index + 1].name));
            }
            break;
        }
        case InstructionId::Gep:
        {
            // getelementptr [N x i32], ptr addrspace(3) @g, i32 0, i32 %index
            code = kFuncGep;
            record.push_back(0); // not inbounds
            record.push_back(m_globalArrayType);
            PushValue(record, data.operands[0], instructionId);
            PushValue(record, Value::ConstantInt(0, TypeId::I32), instructionId);
            PushValue(record, data.operands[1], instructionId);
            break;
        }
        case InstructionId::ExtractValue:
        {
            // EXTRACTVAL: [opval, n x index]
            code = kFuncExtractVal;
            PushValue(record, data.operands[0], instructionId);
            record.push_back(data.operands[1].intBits);
            break;
        }
        case InstructionId::Call:
        {
            code = kFuncCall;
            record.push_back(0);      // attribute set
            record.push_back(0x8000); // calling convention 0, explicit function type
            const FunctionEntry& callee = m_functions[m_functionIndex.at(data.extra)];
            record.push_back(callee.type);
            record.push_back(static_cast<std::uint32_t>(instructionId - callee.valueId));
            for (const Value& operand : data.operands)
                PushValue(record, operand, instructionId);
            break;
        }
        case InstructionId::BitCast:
        case InstructionId::Trunc:
        case InstructionId::ZExt:
        case InstructionId::SExt:
        case InstructionId::FPToUI:
        case InstructionId::FPToSI:
        case InstructionId::UIToFP:
        case InstructionId::SIToFP:
        case InstructionId::FPTrunc:
        case InstructionId::FPExt:
        {
            code = kFuncCast;
            PushValue(record, data.operands[0], instructionId);
            record.push_back(TypeIndexOf(data.resultType));
            record.push_back(CastCode(data.id));
            break;
        }
        default:
        {
            const unsigned binary = BinaryCode(data.id);
            if (binary != ~0u)
            {
                code = kFuncBinop;
                PushValue(record, data.operands[0], instructionId);
                PushValue(record, data.operands[1], instructionId);
                record.push_back(binary);
                break;
            }
            // Nothing else is emitted: the lowering refuses what it cannot model,
            // so this is a defect rather than a case to guess at.
            code = kFuncUnreachable;
            break;
        }
        }

        m_stream.Record(code, record);

        if (producesValue)
            m_instructionIds.emplace(&instruction.Data(), instructionId);
    }

    static unsigned BinaryCode(InstructionId id)
    {
        switch (id)
        {
        case InstructionId::Add:
        case InstructionId::FAdd:
            return kBinopAdd;
        case InstructionId::Sub:
        case InstructionId::FSub:
            return kBinopSub;
        case InstructionId::Mul:
        case InstructionId::FMul:
            return kBinopMul;
        case InstructionId::UDiv:
            return kBinopUDiv;
        case InstructionId::SDiv:
        case InstructionId::FDiv:
            return kBinopSDiv;
        case InstructionId::URem:
            return kBinopURem;
        case InstructionId::SRem:
        case InstructionId::FRem:
            return kBinopSRem;
        case InstructionId::Shl:
            return kBinopShl;
        case InstructionId::LShr:
            return kBinopLShr;
        case InstructionId::AShr:
            return kBinopAShr;
        case InstructionId::And:
            return kBinopAnd;
        case InstructionId::Or:
            return kBinopOr;
        case InstructionId::Xor:
            return kBinopXor;
        default:
            return ~0u;
        }
    }

    static unsigned CastCode(InstructionId id)
    {
        switch (id)
        {
        case InstructionId::Trunc:
            return kCastTrunc;
        case InstructionId::ZExt:
            return kCastZExt;
        case InstructionId::SExt:
            return kCastSExt;
        case InstructionId::FPToUI:
            return kCastFPToUI;
        case InstructionId::FPToSI:
            return kCastFPToSI;
        case InstructionId::UIToFP:
            return kCastUIToFP;
        case InstructionId::SIToFP:
            return kCastSIToFP;
        case InstructionId::FPTrunc:
            return kCastFPTrunc;
        case InstructionId::FPExt:
            return kCastFPExt;
        default:
            return kCastBitCast;
        }
    }

    // LLVM's CmpInst predicates: the ordered/unordered float forms first, then the
    // integer forms at 32.
    static unsigned PredicateCode(InstructionId id, const std::string& predicate)
    {
        const bool floating = id == InstructionId::FCmp;
        if (floating)
        {
            if (predicate == "oeq")
                return 1;
            if (predicate == "ogt")
                return 2;
            if (predicate == "oge")
                return 3;
            if (predicate == "olt")
                return 4;
            if (predicate == "ole")
                return 5;
            if (predicate == "one")
                return 6;
            if (predicate == "ord")
                return 7;
            if (predicate == "uno")
                return 8;
            if (predicate == "ueq")
                return 9;
            if (predicate == "ugt")
                return 10;
            if (predicate == "uge")
                return 11;
            if (predicate == "ult")
                return 12;
            if (predicate == "ule")
                return 13;
            if (predicate == "une")
                return 14;
            if (predicate == "true")
                return 15;
            return 0; // false
        }

        if (predicate == "eq")
            return 32;
        if (predicate == "ne")
            return 33;
        if (predicate == "ugt")
            return 34;
        if (predicate == "uge")
            return 35;
        if (predicate == "ult")
            return 36;
        if (predicate == "ule")
            return 37;
        if (predicate == "sgt")
            return 38;
        if (predicate == "sge")
            return 39;
        if (predicate == "slt")
            return 40;
        if (predicate == "sle")
            return 41;
        return 32;
    }

    const Program& m_program;
    Bitstream m_stream;
    TypeTable m_types;
    std::vector<Constant> m_constants;
    std::vector<FunctionEntry> m_functions;
    std::map<std::string, std::size_t> m_functionIndex;
    std::vector<Metadata> m_metadata;
    std::vector<std::pair<std::string, std::vector<unsigned>>> m_namedMetadata;
    std::map<const InstructionData*, unsigned> m_instructionIds;
    // The groupshared global, when the module has one.
    bool m_hasGlobal = false;
    unsigned m_globalArrayType = 0;
    unsigned m_globalInit = 0;
    unsigned m_properties = 0;
    std::uint64_t m_flags = 0;
    unsigned m_instructionBase = 0;
};

} // namespace

std::vector<std::uint8_t> WriteBitcode(const Program& program)
{
    return ModuleWriter(program).Run();
}

} // namespace SR::Backend::DXIL
