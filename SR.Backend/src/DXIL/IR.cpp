#include "SR/Backend/DXIL/IR.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <sstream>

namespace SR::Backend::DXIL {

std::string_view TypeName(TypeId type)
{
    switch (type)
    {
    case TypeId::Void:
        return "void";
    case TypeId::I1:
        return "i1";
    case TypeId::I8:
        return "i8";
    case TypeId::I16:
        return "i16";
    case TypeId::I32:
        return "i32";
    case TypeId::I64:
        return "i64";
    case TypeId::F32:
        return "float";
    case TypeId::F64:
        return "double";
    case TypeId::Ptr:
        return "ptr";
    case TypeId::Handle:
        return "dx.types.Handle";
    case TypeId::Buffer:
        return "class.RWStructuredBuffer<unsigned int>";
    case TypeId::SharedSlot:
        return "i32";
    case TypeId::WaveMask:
        return "dx.types.fouri32";
    case TypeId::ResRetI32:
        return "dx.types.ResRet.i32";
    }
    return "void";
}

Value Value::ConstantInt(std::uint64_t bits, TypeId type)
{
    Value value;
    value.type = type;
    value.intBits = bits;
    return value;
}

Value Value::ConstantFloat(double number, TypeId type)
{
    Value value;
    value.type = type;
    value.isFloat = true;
    value.floatValue = number;
    return value;
}

Value Value::Undef(TypeId type)
{
    Value value;
    value.type = type;
    value.isUndef = true;
    return value;
}

Value Value::Label(std::string name)
{
    Value value;
    value.isLabel = true;
    value.name = std::move(name);
    return value;
}

Value Value::Named(std::string name, TypeId type)
{
    Value value;
    value.type = type;
    value.name = std::move(name);
    return value;
}

TypeId Instructions::ResultTypeOf(const InstructionData& data)
{
    switch (data.id)
    {
    case InstructionId::ICmp:
    case InstructionId::FCmp:
        return TypeId::I1;
    case InstructionId::Ret:
    case InstructionId::Br:
    case InstructionId::CondBr:
    case InstructionId::Unreachable:
        return TypeId::Void;
    case InstructionId::Call:
        return data.resultType;
    case InstructionId::Select:
        // A select yields one of its arms, so its type is theirs - not the
        // condition's. Taking it from the condition made a select over i32 arms an
        // i1 value, and the mixed arms that followed were refused by LLVM as
        // "zext i32 to i32".
        return data.operands.size() < 2 ? TypeId::I1 : data.operands[1].type;
    case InstructionId::ExtractValue:
        return data.resultType;
    case InstructionId::Gep:
        // A GEP yields the address it computes, so its type is the base pointer's.
        // Taking it from the field nobody sets made every GEP a void instruction,
        // which dropped it from the value numbering and shifted every reference
        // that followed it by one - the validator saw a function where the
        // groupshared global should have been.
        return data.operands.empty() ? TypeId::Void : data.operands.front().type;
    default:
        return data.operands.empty() ? data.resultType : data.operands.front().type;
    }
}

Function* Program::AddFunction(std::string name, TypeId returns)
{
    functions.push_back(std::make_unique<Function>(std::move(name), returns));
    return functions.back().get();
}

namespace {

// Ids are assigned in emission order, so an operand that names an instruction can
// be printed as its number.
using IdMap = std::map<const InstructionData*, std::uint32_t>;

void AssignIds(const Function& function, IdMap& ids)
{
    std::uint32_t next = 0;
    for (const Block& block : function.blocks)
    {
        for (const Instruction& instruction : block.instructions)
        {
            if (instruction.Data().id == InstructionId::Ret || instruction.Data().id == InstructionId::Br ||
                instruction.Data().id == InstructionId::CondBr || instruction.Data().id == InstructionId::Unreachable)
            {
                continue;
            }
            ids.emplace(&instruction.Data(), next++);
        }
    }
}

std::string OperandText(const Value& value, const IdMap& ids)
{
    if (value.isLabel)
        return "%" + value.name;
    if (value.instruction != nullptr)
    {
        const auto it = ids.find(value.instruction.get());
        if (it != ids.end())
            return "%" + std::to_string(it->second);
        return "%undef";
    }
    if (value.isUndef)
        return "undef";
    if (!value.name.empty())
        return "%" + value.name;
    if (value.isFloat)
    {
        char text[64];
        std::snprintf(text, sizeof(text), "%.17g", value.floatValue);
        return text;
    }

    std::uint64_t mask = ~0ull;
    switch (value.type)
    {
    case TypeId::I1:
        mask = 1ull;
        break;
    case TypeId::I8:
        mask = 0xFFull;
        break;
    case TypeId::I16:
        mask = 0xFFFFull;
        break;
    case TypeId::I32:
        mask = 0xFFFFFFFFull;
        break;
    default:
        break;
    }
    return std::to_string(value.intBits & mask);
}

std::string TypedOperand(const Value& value, const IdMap& ids)
{
    return std::string(TypeName(value.type)) + " " + OperandText(value, ids);
}

const char* BinaryName(InstructionId id)
{
    switch (id)
    {
    case InstructionId::Add:
        return "add";
    case InstructionId::Sub:
        return "sub";
    case InstructionId::Mul:
        return "mul";
    case InstructionId::UDiv:
        return "udiv";
    case InstructionId::SDiv:
        return "sdiv";
    case InstructionId::URem:
        return "urem";
    case InstructionId::SRem:
        return "srem";
    case InstructionId::FAdd:
        return "fadd";
    case InstructionId::FSub:
        return "fsub";
    case InstructionId::FMul:
        return "fmul";
    case InstructionId::FDiv:
        return "fdiv";
    case InstructionId::FRem:
        return "frem";
    case InstructionId::And:
        return "and";
    case InstructionId::Or:
        return "or";
    case InstructionId::Xor:
        return "xor";
    case InstructionId::Shl:
        return "shl";
    case InstructionId::LShr:
        return "lshr";
    case InstructionId::AShr:
        return "ashr";
    default:
        return nullptr;
    }
}

std::string PrintInstruction(const Instruction& instruction, const IdMap& ids)
{
    const InstructionData& data = instruction.Data();
    const auto result = ids.find(&data);
    const std::string name = result != ids.end() ? "%" + std::to_string(result->second) + " = " : "  ";

    if (const char* binary = BinaryName(data.id))
    {
        return name + binary + " " + TypedOperand(data.operands[0], ids) + ", " +
               OperandText(data.operands[1], ids);
    }

    switch (data.id)
    {
    case InstructionId::Ret:
        if (data.operands.empty())
            return "  ret void";
        return "  ret " + TypedOperand(data.operands[0], ids);
    case InstructionId::Br:
        return "  br label %" + data.operands[0].name;
    case InstructionId::CondBr:
        return "  br i1 " + OperandText(data.operands[0], ids) + ", label %" + data.operands[1].name +
               ", label %" + data.operands[2].name;
    case InstructionId::Unreachable:
        return "  unreachable";
    case InstructionId::ICmp:
        return name + "icmp " + data.extra + " " + TypedOperand(data.operands[0], ids) + ", " +
               OperandText(data.operands[1], ids);
    case InstructionId::FCmp:
        return name + "fcmp " + data.extra + " " + TypedOperand(data.operands[0], ids) + ", " +
               OperandText(data.operands[1], ids);
    case InstructionId::Select:
        return name + "select " + TypedOperand(data.operands[0], ids) + ", " +
               TypedOperand(data.operands[1], ids) + ", " + TypedOperand(data.operands[2], ids);
    case InstructionId::Phi:
    {
        std::string text = name + "phi " + std::string(TypeName(data.resultType)) + " ";
        for (std::size_t index = 0; index + 1 < data.operands.size(); index += 2)
        {
            if (index != 0)
                text += ", ";
            text += "[ " + OperandText(data.operands[index], ids) + ", %" + data.operands[index + 1].name + " ]";
        }
        return text;
    }
    case InstructionId::Neg:
        // A negate is a subtract from zero, which keeps the width and the type.
        return name + "sub " + TypedOperand(Value::ConstantInt(0, data.operands[0].type), ids) + ", " +
               OperandText(data.operands[0], ids);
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
        const char* verb = data.id == InstructionId::BitCast  ? "bitcast"
                           : data.id == InstructionId::Trunc  ? "trunc"
                           : data.id == InstructionId::ZExt   ? "zext"
                           : data.id == InstructionId::SExt   ? "sext"
                           : data.id == InstructionId::FPToUI ? "fptoui"
                           : data.id == InstructionId::FPToSI ? "fptosi"
                           : data.id == InstructionId::UIToFP ? "uitofp"
                           : data.id == InstructionId::SIToFP ? "sitofp"
                           : data.id == InstructionId::FPTrunc ? "fptrunc"
                                                               : "fpext";
        return name + verb + " " + TypedOperand(data.operands[0], ids) + " to " +
               std::string(TypeName(data.resultType));
    }
    case InstructionId::Alloca:
        return name + "alloca " + std::string(TypeName(data.operands[0].type));
    case InstructionId::Load:
        return name + "load " + std::string(TypeName(data.resultType)) + ", ptr " +
               OperandText(data.operands[0], ids);
    case InstructionId::Store:
        return "  store " + TypedOperand(data.operands[0], ids) + ", ptr " +
               OperandText(data.operands[1], ids);
    case InstructionId::Call:
    {
        std::string text = name + "call " + std::string(TypeName(data.resultType)) + " @" + data.extra + "(";
        for (std::size_t index = 0; index < data.operands.size(); ++index)
        {
            if (index != 0)
                text += ", ";
            text += TypedOperand(data.operands[index], ids);
        }
        return text + ")";
    }
    default:
        return "  ; unsupported instruction";
    }
}

} // namespace

std::string Program::Triple() const
{
    // dxil.dll is the authority here: it answers "Unknown target triple
    // 'dxil-pc-shadermodel6.0-compute'" for the form the LLVM directx target
    // emits, and accepts this one, which is what dxc writes as well. The stage and
    // the shader model are stated by !dx.shaderModel, not by the triple.
    return "dxil-ms-dx";
}

std::string Program::Print() const
{
    std::ostringstream out;
    out << "; DXIL emitted from the shader-recomp IL\n";
    out << "target datalayout = \"e-m:e-p:32:32-i1:32-i8:32-i16:32-i32:32-i64:64-f16:32-f32:32-f64:64-n8:16:32:64\"\n";
    out << "target triple = \"" << Triple() << "\"\n\n";

    // Declare the dx.op functions the calls name.
    std::vector<std::string> declared;
    for (const auto& function : functions)
    {
        for (const Block& block : function->blocks)
        {
            for (const Instruction& instruction : block.instructions)
            {
                const InstructionData& data = instruction.Data();
                if (data.id != InstructionId::Call || data.extra.rfind("dx.op.", 0) != 0)
                    continue;
                if (std::find(declared.begin(), declared.end(), data.extra) != declared.end())
                    continue;
                declared.push_back(data.extra);

                std::string parameters;
                for (std::size_t index = 0; index < data.operands.size(); ++index)
                {
                    if (index != 0)
                        parameters += ", ";
                    parameters += TypeName(data.operands[index].type);
                }
                out << "declare " << TypeName(data.resultType) << " @" << data.extra << "(" << parameters
                    << ")\n";
            }
        }
    }
    if (!declared.empty())
        out << "\n";

    for (const auto& function : functions)
    {
        IdMap ids;
        AssignIds(*function, ids);

        out << "define " << TypeName(function->returnType) << " @" << function->name << "() {\n";
        for (const Block& block : function->blocks)
        {
            out << block.name << ":\n";
            for (const Instruction& instruction : block.instructions)
                out << PrintInstruction(instruction, ids) << "\n";
        }
        out << "}\n\n";
    }

    // The metadata a DXIL module declares: the version it targets, the validator
    // version it needs, the shader model, and the entry point. The entry point
    // names the function itself, its name and its properties, in that order.
    out << "!dx.version = !{!0}\n";
    out << "!dx.valver = !{!0}\n";
    out << "!dx.shaderModel = !{!1}\n";
    out << "!dx.entryPoints = !{!2}\n";
    out << "!0 = !{i32 1, i32 " << shaderModelMinor << "}\n";
    out << "!1 = !{!\"" << (shaderKind == 0 ? "ps" : shaderKind == 1 ? "vs" : "cs") << "\", i32 "
        << shaderModelMajor << ", i32 " << shaderModelMinor << "}\n";
    out << "!2 = !{void ()* @" << (functions.empty() ? std::string("main") : functions.front()->name)
        << ", !\"" << entryPoint << "\", null, null, !3}\n";
    out << "!3 = !{i32 4, !4}\n";
    out << "!4 = !{i32 " << workgroupSize[0] << ", i32 " << workgroupSize[1] << ", i32 " << workgroupSize[2]
        << "}\n";
    return out.str();
}

} // namespace SR::Backend::DXIL
