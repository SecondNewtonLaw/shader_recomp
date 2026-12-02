#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "Container.hpp"
#include "Transcode.hpp"
#include "SR/Backend/DXIL/Rewrite.hpp"
#include "SR/Backend/DXIL/Parse.hpp"
#include "SR/Backend/DXIL/Lower.hpp"
#include "SR/Backend/DXIL/VaBinding.hpp"

namespace SR::Backend::DXIL {
namespace {

std::uint32_t ReadU32(std::span<const std::uint8_t> bytes, std::size_t offset)
{
    std::uint32_t value = 0;
    if (offset + 4 > bytes.size())
        return 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

struct Part
{
    std::string fourcc;
    std::vector<std::uint8_t> body;
};

// A DXBC container is a header, a table of part offsets, and the parts.
std::vector<Part> ReadParts(std::span<const std::uint8_t> bytes)
{
    std::vector<Part> parts;
    if (bytes.size() < 32 || ReadU32(bytes, 0) != 0x43425844u) // "DXBC"
        return parts;

    const std::uint32_t count = ReadU32(bytes, 28);
    const std::uint32_t total = ReadU32(bytes, 24);
    if (total > bytes.size() || count > 32)
        return parts;

    for (std::uint32_t index = 0; index < count; ++index)
    {
        const std::uint32_t offset = ReadU32(bytes, 32 + 4 * index);
        if (offset + 8 > bytes.size())
            return {};
        const std::uint32_t size = ReadU32(bytes, offset + 4);
        if (offset + 8ull + size > bytes.size())
            return {};

        Part part;
        part.fourcc.assign(reinterpret_cast<const char*>(bytes.data() + offset), 4);
        part.body.assign(bytes.begin() + offset + 8, bytes.begin() + offset + 8 + size);
        parts.push_back(std::move(part));
    }

    return parts;
}

// The program header a DXIL part starts with.
struct ProgramHeader
{
    std::uint32_t programVersion = 0;
    std::uint32_t dxilVersion = 0;
    std::uint32_t bitcodeOffset = 0;
    std::uint32_t bitcodeSize = 0;
};

ProgramHeader ReadProgramHeader(std::span<const std::uint8_t> body)
{
    ProgramHeader header;
    if (body.size() < 24 || ReadU32(body, 8) != 0x4c495844u) // "DXIL"
        return header;
    header.programVersion = ReadU32(body, 0);
    header.dxilVersion = ReadU32(body, 12);
    header.bitcodeOffset = ReadU32(body, 16);
    header.bitcodeSize = ReadU32(body, 20);
    return header;
}

bool IsBitcode(std::span<const std::uint8_t> bytes)
{
    return bytes.size() >= 4 && ReadU32(bytes, 0) == 0xDEC04342u;
}

// The container keeps the source's Feature Info part; the module's declared features
// have to be reflected there or the validator refuses the container.
void PatchFeatureInfo(std::vector<std::uint8_t>& container, std::uint32_t flags)
{
    if (container.size() < 32 || ReadU32(container, 0) != 0x43425844u)
        return;
    const std::uint32_t count = ReadU32(container, 28);
    if (count > 32)
        return;
    for (std::uint32_t index = 0; index < count; ++index)
    {
        const std::uint32_t offset = ReadU32(container, 32 + 4 * index);
        if (offset + 12 > container.size())
            return;
        if (std::memcmp(container.data() + offset, "SFI0", 4) != 0)
            continue;
        container[offset + 8] = static_cast<std::uint8_t>(flags & 0xFF);
        container[offset + 9] = static_cast<std::uint8_t>((flags >> 8) & 0xFF);
        container[offset + 10] = static_cast<std::uint8_t>((flags >> 16) & 0xFF);
        container[offset + 11] = static_cast<std::uint8_t>((flags >> 24) & 0xFF);
        return;
    }
}

// A PC container: the reflection parts the source carried, then the program with its
// bitcode. XDAT lives inside the old program part, so it does not survive; STAT
// repeats a declaration-only module and is not carried over.
Result<std::vector<std::uint8_t>> AssembleProgram(const std::vector<Part>& parts, const ProgramHeader& header,
                                                 std::span<const std::uint8_t> bitcode,
                                                 std::span<const std::uint8_t> psv)
{
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> kept;
    for (const Part& part : parts)
    {
        if (part.fourcc == "SFI0" || part.fourcc == "ISG1" || part.fourcc == "OSG1")
            kept.emplace_back(part.fourcc, part.body);
        else if (part.fourcc == "PSV0")
            kept.emplace_back(part.fourcc, psv.empty() ? part.body
                                                       : std::vector<std::uint8_t>(psv.begin(), psv.end()));
    }

    std::vector<std::uint8_t> programPart;
    Append32(programPart, header.programVersion);
    Append32(programPart, 0); // SizeInUint32, patched below
    Append32(programPart, 0x4c495844u); // "DXIL"
    Append32(programPart, header.dxilVersion);
    Append32(programPart, 16);
    Append32(programPart, static_cast<std::uint32_t>(bitcode.size()));
    programPart.insert(programPart.end(), bitcode.begin(), bitcode.end());
    while (programPart.size() % 4 != 0)
        programPart.push_back(0);

    const auto words = static_cast<std::uint32_t>(programPart.size() / 4);
    programPart[4] = static_cast<std::uint8_t>(words & 0xFF);
    programPart[5] = static_cast<std::uint8_t>((words >> 8) & 0xFF);
    programPart[6] = static_cast<std::uint8_t>((words >> 16) & 0xFF);
    programPart[7] = static_cast<std::uint8_t>((words >> 24) & 0xFF);
    kept.emplace_back("DXIL", std::move(programPart));

    return AssembleParts(kept);
}

} // namespace

namespace {

// The part of a container that holds the program, and the header that addresses it.
// A console container keeps an XDAT block in DXIL and repeats the program in STAT, so
// both are candidates and the payload decides.
bool LocateProgram(const std::vector<Part>& parts, const Part*& program, ProgramHeader& header)
{
    for (const char* name : {"DXIL", "STAT"})
    {
        for (const Part& part : parts)
        {
            if (part.fourcc != name)
                continue;
            const ProgramHeader candidate = ReadProgramHeader(part.body);
            if (candidate.bitcodeOffset < 16 || candidate.bitcodeSize == 0)
                continue;
            const std::size_t start = 8 + candidate.bitcodeOffset;
            if (start + candidate.bitcodeSize > part.body.size())
                continue;
            if (!IsBitcode(std::span<const std::uint8_t>(part.body).subspan(start, candidate.bitcodeSize)))
                continue;

            program = &part;
            header = candidate;
            return true;
        }
    }
    return false;
}

} // namespace

Result<std::vector<std::uint8_t>> InsertProbeContainer(const std::vector<std::uint8_t>& source)
{
    const std::vector<Part> parts = ReadParts(source);
    if (parts.empty())
        return std::unexpected(Diagnostic::Error("SR-DXIL-043", "the source is not a DXBC container", 0));

    const Part* program = nullptr;
    ProgramHeader header;
    if (!LocateProgram(parts, program, header))
        return std::unexpected(Diagnostic::Error("SR-DXIL-044", "the container has no part holding DXIL bitcode", 0));

    const auto bitcode = std::span<const std::uint8_t>(program->body)
                             .subspan(8 + header.bitcodeOffset, header.bitcodeSize);

    const auto rewritten = InsertProbe(bitcode);
    if (!rewritten)
        return std::unexpected(rewritten.error());

    const auto assembled = AssembleProgram(parts, header, *rewritten, {});
    if (!assembled)
        return std::unexpected(assembled.error());
    return SignContainer(*assembled);
}

Result<std::vector<std::uint8_t>> AppendConstantProbe(const std::vector<std::uint8_t>& source)
{
    const std::vector<Part> parts = ReadParts(source);
    if (parts.empty())
        return std::unexpected(Diagnostic::Error("SR-DXIL-043", "the source is not a DXBC container", 0));

    const Part* program = nullptr;
    ProgramHeader header;
    if (!LocateProgram(parts, program, header))
        return std::unexpected(Diagnostic::Error("SR-DXIL-044", "the container has no part holding DXIL bitcode", 0));

    const auto bitcode = std::span<const std::uint8_t>(program->body)
                             .subspan(8 + header.bitcodeOffset, header.bitcodeSize);

    auto module = ReadBitstream(bitcode);
    if (!module)
        return std::unexpected(module.error());

    // i32 is type 1 in every module this writer produces; the probe only needs a
    // constant the module does not already have.
    const auto appended = AppendIntConstant(*module, 1, 0x5EEDu);
    if (!appended)
        return std::unexpected(appended.error());

    const auto rewritten = WriteBitstream(*module);
    if (!rewritten)
        return std::unexpected(rewritten.error());

    const auto assembled = AssembleProgram(parts, header, *rewritten, {});
    if (!assembled)
        return std::unexpected(assembled.error());
    return SignContainer(*assembled);
}

Result<std::vector<std::uint8_t>> AppendTypeProbe(const std::vector<std::uint8_t>& source)
{
    const std::vector<Part> parts = ReadParts(source);
    if (parts.empty())
        return std::unexpected(Diagnostic::Error("SR-DXIL-043", "the source is not a DXBC container", 0));

    const Part* program = nullptr;
    ProgramHeader header;
    if (!LocateProgram(parts, program, header))
        return std::unexpected(Diagnostic::Error("SR-DXIL-044", "the container has no part holding DXIL bitcode", 0));

    const auto bitcode = std::span<const std::uint8_t>(program->body)
                             .subspan(8 + header.bitcodeOffset, header.bitcodeSize);

    auto module = ReadBitstream(bitcode);
    if (!module)
        return std::unexpected(module.error());

    // ResBind is { i32, i32, i32, i8 }: lower, upper, space, class.
    const auto added = AppendNamedStruct(*module, "dx.types.ResBind", {1, 1, 1, 4});
    if (!added)
        return std::unexpected(added.error());

    const auto rewritten = WriteBitstream(*module);
    if (!rewritten)
        return std::unexpected(rewritten.error());

    const auto assembled = AssembleProgram(parts, header, *rewritten, {});
    if (!assembled)
        return std::unexpected(assembled.error());
    return SignContainer(*assembled);
}

Result<std::string> DumpContainerBlocks(const std::vector<std::uint8_t>& source)
{
    const std::vector<Part> parts = ReadParts(source);
    if (parts.empty())
        return std::unexpected(Diagnostic::Error("SR-DXIL-043", "the source is not a DXBC container", 0));

    const Part* program = nullptr;
    ProgramHeader header;
    if (!LocateProgram(parts, program, header))
        return std::unexpected(Diagnostic::Error("SR-DXIL-044", "the container has no part holding DXIL bitcode", 0));

    const auto bitcode = std::span<const std::uint8_t>(program->body)
                             .subspan(8 + header.bitcodeOffset, header.bitcodeSize);
    const auto module = ReadBitstream(bitcode);
    if (!module)
        return std::unexpected(module.error());
    return DumpBlocks(*module);
}

Result<std::vector<std::uint8_t>> RewriteContainer(const std::vector<std::uint8_t>& source)
{
    const std::vector<Part> parts = ReadParts(source);
    if (parts.empty())
        return std::unexpected(Diagnostic::Error("SR-DXIL-043", "the source is not a DXBC container", 0));

    const Part* program = nullptr;
    ProgramHeader header;
    for (const char* name : {"DXIL", "STAT"})
    {
        for (const Part& part : parts)
        {
            if (part.fourcc != name)
                continue;
            const ProgramHeader candidate = ReadProgramHeader(part.body);
            if (candidate.bitcodeOffset < 16 || candidate.bitcodeSize == 0)
                continue;
            const std::size_t start = 8 + candidate.bitcodeOffset;
            if (start + candidate.bitcodeSize > part.body.size())
                continue;
            if (!IsBitcode(std::span<const std::uint8_t>(part.body).subspan(start, candidate.bitcodeSize)))
                continue;

            program = &part;
            header = candidate;
            break;
        }
        if (program != nullptr)
            break;
    }

    if (program == nullptr)
        return std::unexpected(Diagnostic::Error("SR-DXIL-044", "the container has no part holding DXIL bitcode", 0));

    const auto bitcode = std::span<const std::uint8_t>(program->body)
                             .subspan(8 + header.bitcodeOffset, header.bitcodeSize);

    // Read every record and write them back: the pass that follows this one inserts
    // instructions, and this is the step that proves the pair reproduces a module the
    // validator still accepts.
    const auto rewritten = RoundTripBitcode(bitcode);
    if (!rewritten)
        return std::unexpected(rewritten.error());

    const auto assembled = AssembleProgram(parts, header, *rewritten, {});
    if (!assembled)
        return std::unexpected(assembled.error());
    return SignContainer(*assembled);
}

Result<std::vector<std::uint8_t>> RetargetContainer(const std::vector<std::uint8_t>& source,
                                                    const ContainerOptions& options)
{
    // The VA contract is fixed by the layer; the options carry the runtime binding
    // table, which is read by the shader at dispatch time, not by this pass.
    (void)options;
    const std::vector<Part> parts = ReadParts(source);
    if (parts.empty())
        return std::unexpected(
            Diagnostic::Error("SR-DXIL-043", "the source is not a DXBC container", 0));

    // The program part is the one whose header addresses an LLVM bitstream. A
    // console container keeps an XDAT block in DXIL and repeats the program in
    // STAT, so both are candidates and the payload decides.
    const Part* program = nullptr;
    ProgramHeader header;
    for (const char* name : {"DXIL", "STAT"})
    {
        for (const Part& part : parts)
        {
            if (part.fourcc != name)
                continue;
            const ProgramHeader candidate = ReadProgramHeader(part.body);
            if (candidate.bitcodeOffset < 16 || candidate.bitcodeSize == 0)
                continue;
            const std::size_t start = 8 + candidate.bitcodeOffset;
            if (start + candidate.bitcodeSize > part.body.size())
                continue;
            if (!IsBitcode(std::span<const std::uint8_t>(part.body).subspan(start, candidate.bitcodeSize)))
                continue;

            program = &part;
            header = candidate;
            break;
        }
        if (program != nullptr)
            break;
    }

    if (program == nullptr)
        return std::unexpected(
            Diagnostic::Error("SR-DXIL-044", "the container has no part holding DXIL bitcode", 0));

    // The module keeps everything it says about itself; only the triple, the named
    // metadata DXIL does not define, and the console memory intrinsics are touched.
    const auto bitcode = std::span<const std::uint8_t>(program->body)
                             .subspan(8 + header.bitcodeOffset, header.bitcodeSize);

    const auto retargeted = TranscodeModule(bitcode, TranscodeOptions{});
    if (!retargeted)
        return std::unexpected(retargeted.error());

    std::span<const std::uint8_t> psv;
    for (const Part& part : parts)
    {
        if (part.fourcc == "PSV0")
            psv = part.body;
    }

    // A console shader reaches memory through raw GPU virtual addresses. With the
    // layer's binding, each access becomes a lookup in its range table and an access
    // through the typed UAV the table names; the module moves to shader model 6.6 for
    // createHandleFromBinding. Without a binding, it is refused by name.
    const auto parsed = ParseModule(*retargeted);
    if (!parsed)
        return std::unexpected(parsed.error());

    const DxilFunction* consoleFunction = nullptr;
    for (const DxilFunction& function : parsed->functions)
    {
        if (function.name.rfind("xbox.", 0) == 0)
        {
            consoleFunction = &function;
            break;
        }
    }

    if (consoleFunction != nullptr && options.vaBinding.tableCapacity == 0)
    {
        const bool isStore = consoleFunction->name.find("store") != std::string::npos;
        std::string message =
            std::string("console global ") + (isStore ? "store" : "load") +
            " needs a VA binding map: the module calls '" + consoleFunction->name +
            "', whose i64 operand is a raw GPU virtual address read through the resource handle, and no "
            "dx.op " + (isStore ? "store" : "load") + " can address one";
        return std::unexpected(Diagnostic::Error("SR-DXIL-032", std::move(message), 0));
    }

    std::vector<std::uint8_t> module = *retargeted;
    std::vector<std::uint8_t> psvOut(psv.begin(), psv.end());
    std::uint32_t featureFlags = 0;
    ProgramHeader emitted = header;
    if (consoleFunction != nullptr)
    {
        VaBindingContract contract;
        contract.tableCapacity = options.vaBinding.tableCapacity;
        contract.uavCount = options.vaBinding.uavCapacity != 0 ? options.vaBinding.uavCapacity
                                                              : options.vaBinding.tableCapacity;
        const auto bound = BindVaAddresses(module, psv, contract);
        if (!bound)
            return std::unexpected(bound.error());
        module = std::move(bound->bitcode);
        psvOut = std::move(bound->psv0);
        featureFlags = static_cast<std::uint32_t>(bound->featureFlags);
        // Keep the features the source already declared (wave ops, doubles, ...) and
        // add the ones the lowering needs.
        for (const Part& part : parts)
        {
            if (part.fourcc == "SFI0" && part.body.size() >= 4)
                featureFlags |= ReadU32(part.body, 0);
        }
        if (bound->bumpedShaderModel)
        {
            emitted.programVersion = (header.programVersion & ~0xFu) | 6u;
            emitted.dxilVersion = 0x106u;
        }
    }

    const auto assembled = AssembleProgram(parts, emitted, module, psvOut);
    if (!assembled)
        return std::unexpected(assembled.error());

    // D3D12 checks the digest in the header before it reads a single part, and the
    // digest is not the MD5 the assembler writes: only dxil.dll produces the value
    // the runtime accepts. Signing also runs the validator, which is what turns a
    // module carrying constructs DXIL does not define into a diagnostic here
    // rather than a corrupt-shader error in the runtime.
    std::vector<std::uint8_t> signed_ = *assembled;
    PatchFeatureInfo(signed_, featureFlags);
    return SignContainer(signed_);
}

} // namespace SR::Backend::DXIL
