#include "Container.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include "SR/Backend/DXIL/Bitcode.hpp"

namespace SR::Backend::DXIL {
namespace {

// The four character codes the container is made of.
constexpr std::uint32_t FourCC(std::string_view code)
{
    return static_cast<std::uint32_t>(static_cast<unsigned char>(code[0])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(code[1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(code[2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(code[3])) << 24);
}

constexpr std::uint32_t kContainerFourCC = FourCC("DXBC");
constexpr std::uint32_t kPartFourCC = FourCC("DXIL");
constexpr std::uint32_t kDxilMagic = FourCC("DXIL");

constexpr std::uint16_t kContainerMajor = 1;
constexpr std::uint16_t kContainerMinor = 0;

// DxilBitcodeHeader is { DxilMagic, DxilVersion, BitcodeOffset, BitcodeSize } and
// BitcodeOffset is its own size, so the bitcode follows it directly.
constexpr std::uint32_t kBitcodeOffset = 16;
constexpr std::uint32_t kProgramHeaderSize = 24;

void Append16(std::vector<std::uint8_t>& bytes, std::uint16_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

// ------------------------------------------------------------------------ MD5
//
// The container header carries an MD5 of the container with the digest field
// excluded. Nothing validates it, but it is the value D3D12GetShaderHash and the
// pipeline cache read, so it has to be a real digest.

class Md5
{
public:
    Md5()
    {
        m_state = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u};
    }

    void Update(const std::uint8_t* data, std::size_t size)
    {
        m_length += size;
        while (size > 0)
        {
            const std::size_t take = std::min(size, m_buffer.size() - m_used);
            std::memcpy(m_buffer.data() + m_used, data, take);
            m_used += take;
            data += take;
            size -= take;
            if (m_used == m_buffer.size())
            {
                Block(m_buffer.data());
                m_used = 0;
            }
        }
    }

    std::array<std::uint8_t, 16> Final()
    {
        const std::uint64_t bits = m_length * 8;
        const std::uint8_t pad = 0x80;
        Update(&pad, 1);
        const std::uint8_t zero = 0;
        while (m_used != 56)
            Update(&zero, 1);
        for (unsigned index = 0; index < 8; ++index)
        {
            const std::uint8_t byte = static_cast<std::uint8_t>((bits >> (8 * index)) & 0xFF);
            Update(&byte, 1);
        }

        std::array<std::uint8_t, 16> digest{};
        for (unsigned word = 0; word < 4; ++word)
        {
            for (unsigned byte = 0; byte < 4; ++byte)
                digest[word * 4 + byte] = static_cast<std::uint8_t>((m_state[word] >> (8 * byte)) & 0xFF);
        }
        return digest;
    }

private:
    static std::uint32_t Rotate(std::uint32_t value, unsigned bits)
    {
        return (value << bits) | (value >> (32 - bits));
    }

    void Block(const std::uint8_t* block)
    {
        static const std::array<std::uint32_t, 64> shifts = {
            7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 7,  12, 17, 22, 5,  9,  14, 20, 5,  9,
            14, 20, 5,  9,  14, 20, 5,  9,  14, 20, 4,  11, 16, 23, 4,  11, 16, 23, 4,  11, 16, 23,
            4,  11, 16, 23, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21, 6,  10, 15, 21};

        std::array<std::uint32_t, 16> words{};
        for (unsigned index = 0; index < 16; ++index)
        {
            words[index] = static_cast<std::uint32_t>(block[index * 4]) |
                           (static_cast<std::uint32_t>(block[index * 4 + 1]) << 8) |
                           (static_cast<std::uint32_t>(block[index * 4 + 2]) << 16) |
                           (static_cast<std::uint32_t>(block[index * 4 + 3]) << 24);
        }

        std::uint32_t a = m_state[0];
        std::uint32_t b = m_state[1];
        std::uint32_t c = m_state[2];
        std::uint32_t d = m_state[3];

        for (unsigned index = 0; index < 64; ++index)
        {
            std::uint32_t function = 0;
            unsigned word = 0;
            if (index < 16)
            {
                function = (b & c) | (~b & d);
                word = index;
            }
            else if (index < 32)
            {
                function = (d & b) | (~d & c);
                word = (5 * index + 1) % 16;
            }
            else if (index < 48)
            {
                function = b ^ c ^ d;
                word = (3 * index + 5) % 16;
            }
            else
            {
                function = c ^ (b | ~d);
                word = (7 * index) % 16;
            }

            static const std::array<std::uint32_t, 64> constants = {
                0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu, 0xf57c0fafu, 0x4787c62au, 0xa8304613u,
                0xfd469501u, 0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu, 0x6b901122u, 0xfd987193u,
                0xa679438eu, 0x49b40821u, 0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau, 0xd62f105du,
                0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u, 0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu,
                0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au, 0xfffa3942u, 0x8771f681u, 0x6d9d6122u,
                0xfde5380cu, 0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u, 0x289b7ec6u, 0xeaa127fau,
                0xd4ef3085u, 0x04881d05u, 0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u, 0xf4292244u,
                0x432aff97u, 0xab9423a7u, 0xfc93a039u, 0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
                0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u, 0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu,
                0xeb86d391u};

            const std::uint32_t next = d;
            d = c;
            c = b;
            b = b + Rotate(a + function + constants[index] + words[word], shifts[index]);
            a = next;
        }

        m_state[0] += a;
        m_state[1] += b;
        m_state[2] += c;
        m_state[3] += d;
    }

    std::array<std::uint32_t, 4> m_state{};
    std::array<std::uint8_t, 64> m_buffer{};
    std::size_t m_used = 0;
    std::uint64_t m_length = 0;
};

// --------------------------------------------------------------- the parts
//
// D3D12 reads the pipeline state validation record before it looks at the module:
// it is where the shader stage, the thread group size, the entry point name and
// the resource bindings live. The layout is versioned by size, so the fields a
// consumer does not know are simply absent. The shape below is the one dxc emits
// for a compute shader with no resources, and it is reproduced byte for byte:

//   u32 RuntimeInfoSize (56), u32 ResourceBindInfoSize, u32 SignatureElementSize
//   PSVRuntimeInfo3 (56 bytes): the stage, the wave lane bounds, the signature
//     counts, the thread group size, the entry name offset and, closing it, the
//     size of the string table that follows
//   the string table: a leading NUL, the name, a NUL, padded to a word
//   one word of padding

// The validator picks the record's shape from the validator version the module
// declares, and refuses a container whose part disagrees. This is the shape for
// validator 1.4 through 1.9, the newest in circulation: the stage-specific
// union, the wave lane bounds, the stage and the signature counts. The thread
// group size and the entry name arrived in later revisions and are not part of
// this one; the module's !dx.entryPoints states both.
constexpr std::uint32_t kPsvRuntimeInfoSize = 36;
constexpr std::uint32_t kPsvStageCompute = 5;
constexpr std::uint32_t kPsvResourceBindInfoSize = 16;
// PSVResourceType::UAVStructured.
constexpr std::uint32_t kPsvUavStructured = 8;

std::vector<std::uint8_t> BuildPsv0(const Program& program)
{
    // The layout is the one SimplePSV reads (DxilContainerValidation.cpp:810) and
    // the one ReadOrWrite writes (PSV.h:1183): the record begins with the runtime
    // info's size, not with a size triple, and every table after the info is
    // preceded by its own count.
    //
    //   u32 RuntimeInfoSize
    //   PSVRuntimeInfo1  (36 bytes: the stage union, the wave lane bounds, the
    //                     stage, the signature counts and the output vectors)
    //   u32 ResourceCount
    //   [u32 ResourceBindInfoSize, PSVResourceBindInfo0 * count]   when count > 0
    //   u32 StringTableSize
    //   u32 SemanticIndexTableEntries
    std::vector<std::uint8_t> body;
    Append32(body, kPsvRuntimeInfoSize);

    // PSVRuntimeInfo1, as PSV.h declares it.
    Append32(body, 0);           // the stage-specific union, empty for compute
    Append32(body, 0);
    Append32(body, 0);
    Append32(body, 0);
    Append32(body, 0);           // MinimumExpectedWaveLaneCount
    Append32(body, 0xFFFFFFFFu); // MaximumExpectedWaveLaneCount: unused
    Append32(body, kPsvStageCompute);
    Append32(body, 0);           // signature element counts and input vectors
    Append32(body, 0);           // SigOutputVectors[4]

    Append32(body, program.testBuffer ? 1u : 0u);
    if (program.testBuffer)
    {
        Append32(body, kPsvResourceBindInfoSize);
        Append32(body, kPsvUavStructured); // ResType
        Append32(body, 0);                 // Space
        Append32(body, 0);                 // LowerBound
        Append32(body, 0);                 // UpperBound: one element
    }

    Append32(body, 0); // StringTableSize
    Append32(body, 0); // SemanticIndexTableEntries
    return body;
}

// SFI0 is the shader feature mask, and the validator regenerates it from the module
// (DxilContainerValidation.cpp, VerifyFeatureInfoMatches) and compares. The one bit
// a lowered shader sets is ShaderFeatureInfo_Int64Ops (DxilConstants.h) when the
// module does 64-bit integer arithmetic.
std::vector<std::uint8_t> BuildFeatureInfo(const Program& program)
{
    std::uint64_t features = 0;
    if (program.usesInt64)
        features |= 0x8000ull; // ShaderFeatureInfo_Int64Ops
    if (program.usesFloat64)
        features |= 0x1ull; // ShaderFeatureInfo_Doubles
    if (program.usesWaveOps)
        features |= 0x4000ull; // ShaderFeatureInfo_WaveOps

    std::vector<std::uint8_t> body;
    Append32(body, static_cast<std::uint32_t>(features & 0xFFFFFFFFu));
    Append32(body, static_cast<std::uint32_t>(features >> 32));
    return body;
}

// ISG1 and OSG1 state the signature: no elements, and the signature version the
// container declares.
std::vector<std::uint8_t> BuildSignature()
{
    std::vector<std::uint8_t> body;
    Append32(body, 0); // element count
    Append32(body, 8); // signature version
    return body;
}

} // namespace

void Append32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
}

std::vector<std::uint8_t> AssembleContainer(const Program& program)
{
    const std::vector<std::uint8_t> bitcode = WriteBitcode(program);

    // DxilProgramHeader: the shader version, the size of the program in words, and
    // the bitcode header. ProgramVersion packs the kind with the shader model, so
    // compute 6.0 is 0x00050060.
    std::vector<std::uint8_t> part;
    part.reserve(kProgramHeaderSize + bitcode.size() + 3);

    const std::uint32_t programVersion =
        (program.shaderKind << 16) | ((program.shaderModelMajor & 0xF) << 4) | (program.shaderModelMinor & 0xF);
    Append32(part, programVersion);
    Append32(part, 0); // SizeInUint32, patched once the bitcode is padded
    Append32(part, kDxilMagic);
    // The DXIL version tracks the shader model: 1.0 for 6.0, 1.6 for 6.6.
    Append32(part, 0x100u | (program.shaderModelMinor & 0xF));
    Append32(part, kBitcodeOffset);
    Append32(part, static_cast<std::uint32_t>(bitcode.size()));
    part.insert(part.end(), bitcode.begin(), bitcode.end());
    while (part.size() % 4 != 0)
        part.push_back(0);

    // The size covers the program header as well, in 32-bit words.
    const std::uint32_t programWords = static_cast<std::uint32_t>(part.size() / 4);
    part[4] = static_cast<std::uint8_t>(programWords & 0xFF);
    part[5] = static_cast<std::uint8_t>((programWords >> 8) & 0xFF);
    part[6] = static_cast<std::uint8_t>((programWords >> 16) & 0xFF);
    part[7] = static_cast<std::uint8_t>((programWords >> 24) & 0xFF);

    // The parts dxc writes ahead of the program, in the same order. The statistics
    // and hash parts are not written: neither is validated.
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> parts;
    parts.emplace_back("SFI0", BuildFeatureInfo(program));
    parts.emplace_back("ISG1", BuildSignature());
    parts.emplace_back("OSG1", BuildSignature());
    parts.emplace_back("PSV0", BuildPsv0(program));
    parts.emplace_back("DXIL", std::move(part));

    return AssembleParts(parts);
}

std::vector<std::uint8_t> AssembleParts(
    const std::vector<std::pair<std::string, std::vector<std::uint8_t>>>& parts)
{
    const auto fourcc = [](const std::string& name) {
        return name.size() == 4 ? FourCC(std::string_view(name)) : kPartFourCC;
    };

    const auto partCount = static_cast<std::uint32_t>(parts.size());
    const std::uint32_t headerSize = 32 + 4 * partCount;

    std::uint32_t containerSize = headerSize;
    for (const auto& entry : parts)
        containerSize += 8 + static_cast<std::uint32_t>(entry.second.size());

    std::vector<std::uint8_t> container;
    container.reserve(containerSize);

    Append32(container, kContainerFourCC);
    for (unsigned index = 0; index < 16; ++index)
        container.push_back(0); // the digest, patched below
    Append16(container, kContainerMajor);
    Append16(container, kContainerMinor);
    Append32(container, containerSize);
    Append32(container, partCount);

    std::uint32_t offset = headerSize;
    for (const auto& entry : parts)
    {
        Append32(container, offset);
        offset += 8 + static_cast<std::uint32_t>(entry.second.size());
    }

    for (const auto& entry : parts)
    {
        Append32(container, fourcc(entry.first));
        Append32(container, static_cast<std::uint32_t>(entry.second.size()));
        container.insert(container.end(), entry.second.begin(), entry.second.end());
    }

    // The digest covers the container with the digest field excluded.
    Md5 md5;
    md5.Update(container.data() + 20, container.size() - 20);
    const auto digest = md5.Final();
    std::memcpy(container.data() + 4, digest.data(), digest.size());

    return container;
}

} // namespace SR::Backend::DXIL
