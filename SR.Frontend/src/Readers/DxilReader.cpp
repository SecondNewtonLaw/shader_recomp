#include "SR/Frontend/Readers/DxilReader.hpp"

#include <cstring>
#include <string>
#include <utility>

#include "SR/Common/ByteReader.hpp"
#include "SR/Frontend/Container/DxbcContainer.hpp"
#include "SR/Frontend/Container/DxilProgram.hpp"

// ProgramHeader/BitcodeHeader layout follows DXC's DxilContainer.h.
namespace SR::Frontend {
namespace {

constexpr std::uint32_t kDxilMagic = 0x4c495844u; // "DXIL"
constexpr std::uint32_t kProgramHeaderSize = 24;

Diagnostic MakeError(std::string code, std::string message, std::uint32_t offset)
{
    return Diagnostic::Error(std::move(code), std::move(message), offset);
}

// The pipeline state validation record names the entry point as an offset into a
// string table that closes the part. The table is framed by its size, so it is
// found from the end: the part ends with the table, then a word of padding. The
// runtime info states its own size, which bounds where the table can start.
std::string ReadEntryName(std::span<const std::uint8_t> body)
{
    constexpr std::uint32_t kRuntimeInfoOffset = 12;
    constexpr std::uint32_t kEntryNameField = 40; // PSVRuntimeInfo3
    constexpr std::uint32_t kEntryNameFieldEnd = kEntryNameField + 4;

    if (body.size() < kRuntimeInfoOffset + kEntryNameFieldEnd + 4)
        return {};

    const std::uint32_t runtimeInfoSize = DxilProgram::ReadU32(body, 0);
    if (runtimeInfoSize < kEntryNameFieldEnd)
        return {}; // the entry name field arrived with the third revision

    const std::uint32_t nameOffset = DxilProgram::ReadU32(body, kRuntimeInfoOffset + kEntryNameField);
    // The table starts at the end of the runtime info, and its size is the last
    // word of that info. A record that grew an extension block moves the table
    // further along, which is why the scan walks back from the end.
    const std::size_t firstStart = kRuntimeInfoOffset + runtimeInfoSize;

    for (const std::size_t end : {body.size(), body.size() - 4})
    {
        for (std::size_t start = end; start >= firstStart && start >= 16; start -= 4)
        {
            const std::uint32_t size = DxilProgram::ReadU32(body, start - 4);
            if (size != end - start || size <= nameOffset || start + size > body.size())
                continue;
            if (body[start] != 0 || body[start + size - 1] != 0)
                continue;

            const auto* text = reinterpret_cast<const char*>(body.data() + start + nameOffset);
            const std::size_t limit = size - nameOffset;
            const std::size_t length = ::strnlen(text, limit);
            if (length == limit)
                continue;
            return std::string(text, length);
        }
    }

    return {};
}

IL::Stage StageFromShaderKind(std::uint32_t kind) noexcept
{
    switch (kind)
    {
    case 0:
        return IL::Stage::Fragment;
    case 1:
        return IL::Stage::Vertex;
    case 2:
        return IL::Stage::Geometry;
    case 3:
        return IL::Stage::TessControl;
    case 4:
        return IL::Stage::TessEval;
    case 5:
        return IL::Stage::Compute;
    case 7:
        return IL::Stage::Mesh;
    case 8:
        return IL::Stage::Task;
    default:
        return IL::Stage::Unknown;
    }
}

} // namespace

BinaryFormat DxilReader::Format() const
{
    return BinaryFormat::Dxil;
}

std::string_view DxilReader::Name() const
{
    return "dxil";
}

bool DxilReader::Probe(std::span<const std::uint8_t> bytes) const
{
    const auto container = DxbcContainer::Parse(bytes);
    return container.has_value() && container->IsDxil();
}

Result<DecodedShader> DxilReader::Read(std::span<const std::uint8_t> bytes) const
{
    const auto container = DxbcContainer::Parse(bytes);
    if (!container)
        return std::unexpected(container.error());

    const DxbcChunk* part = container->Find("DXIL");
    if (!part)
        return std::unexpected(MakeError("SR-DXIL-001", "missing DXIL part", 0));

    // A console container keeps an XDAT block in the DXIL part and repeats the
    // program in STAT, so a part whose payload is not a bitstream is skipped
    // rather than handed back as if it were code.
    bool fromStat = false;
    if (!DxilProgram::HasBitcode(part->data))
    {
        const DxbcChunk* stat = container->Find("STAT");
        if (stat != nullptr && DxilProgram::HasBitcode(stat->data))
        {
            part = stat;
            fromStat = true;
        }
    }

    if (part->data.size() < kProgramHeaderSize)
        return std::unexpected(MakeError("SR-DXIL-002", "truncated DXIL program header", part->offset));

    ByteReader reader(part->data);
    const auto programVersion = reader.readU32();
    const auto sizeInUint32 = reader.readU32();
    const auto bitcodeMagic = reader.readU32();
    const auto dxilVersion = reader.readU32();
    const auto bitcodeOffset = reader.readU32();
    const auto bitcodeSize = reader.readU32();

    if (!programVersion || !sizeInUint32 || !bitcodeMagic || !dxilVersion || !bitcodeOffset || !bitcodeSize)
        return std::unexpected(MakeError("SR-DXIL-002", "truncated DXIL program header", part->offset));

    if (*bitcodeMagic != kDxilMagic)
        return std::unexpected(MakeError("SR-DXIL-003", "invalid DXIL bitcode magic", part->offset + 8));

    if (*sizeInUint32 * 4ull > part->data.size())
        return std::unexpected(MakeError("SR-DXIL-004", "DXIL program size exceeds the part", part->offset + 4));

    if (*bitcodeOffset < 16)
        return std::unexpected(MakeError("SR-DXIL-005", "invalid DXIL bitcode offset", part->offset + 16));

    const std::uint64_t bitcodeStart = 8ull + *bitcodeOffset;
    const std::uint64_t bitcodeEnd = bitcodeStart + *bitcodeSize;
    if (bitcodeEnd > part->data.size())
        return std::unexpected(MakeError("SR-DXIL-005", "DXIL bitcode exceeds the part", part->offset + 16));

    DecodedShader shader;
    shader.format = BinaryFormat::Dxil;
    shader.architecture = "dxil";
    shader.programVersion = *programVersion;
    shader.shaderModel = *programVersion & 0xffffu;
    shader.stage = StageFromShaderKind((*programVersion >> 16) & 0xffffu);

    const auto* begin = part->data.data() + bitcodeStart;
    const auto* end = part->data.data() + bitcodeEnd;
    shader.rawBytecode.assign(begin, end);

    if (const DxbcChunk* psv = container->Find("PSV0"))
    {
        shader.entryPoint = ReadEntryName(psv->data);
        if (shader.entryPoint.empty() && !psv->data.empty())
            shader.notes.push_back("the PSV0 entry point name was not readable");
    }

    if (fromStat)
    {
        shader.notes.push_back("the program part is STAT; the DXIL part carries an XDAT block");
        shader.architecture = "dxil-xbox";
    }

    return shader;
}

} // namespace SR::Frontend
