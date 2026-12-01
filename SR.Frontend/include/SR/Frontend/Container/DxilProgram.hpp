#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

// The program header a DXIL part starts with, from DXC's DxilContainer.h:
//
//   struct DxilProgramHeader {
//       uint32_t ProgramVersion;   // (shader kind << 16) | (major << 4) | minor
//       uint32_t SizeInUint32;     // the header and the padded bitcode, in words
//       DxilBitcodeHeader BitcodeHeader {
//           uint32_t DxilMagic;    // "DXIL"
//           uint32_t DxilVersion;
//           uint32_t BitcodeOffset; // from the bitcode header to the bitcode
//           uint32_t BitcodeSize;
//       };
//   };
//
// A PC container puts this in the DXIL part. A console container keeps an XDAT
// block in the DXIL part instead and repeats the program in STAT, so what a part
// really holds is decided by whether its payload is an LLVM bitstream.
namespace SR::Frontend::DxilProgram {

inline constexpr std::uint32_t kMagic = 0x4c495844u; // "DXIL"
inline constexpr std::uint32_t kHeaderSize = 24;
inline constexpr std::uint32_t kBitstreamMagic = 0xDEC04342u; // 'B', 'C', 0xC0, 0xDE

struct Header
{
    std::uint32_t programVersion = 0;
    std::uint32_t sizeInUint32 = 0;
    std::uint32_t magic = 0;
    std::uint32_t dxilVersion = 0;
    std::uint32_t bitcodeOffset = 0;
    std::uint32_t bitcodeSize = 0;
};

inline std::uint32_t ReadU32(std::span<const std::uint8_t> bytes, std::size_t offset) noexcept
{
    std::uint32_t value = 0;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

// The header a part starts with, when it starts with one.
[[nodiscard]] inline std::optional<Header> Parse(std::span<const std::uint8_t> part) noexcept
{
    if (part.size() < kHeaderSize)
        return std::nullopt;

    Header header;
    header.programVersion = ReadU32(part, 0);
    header.sizeInUint32 = ReadU32(part, 4);
    header.magic = ReadU32(part, 8);
    header.dxilVersion = ReadU32(part, 12);
    header.bitcodeOffset = ReadU32(part, 16);
    header.bitcodeSize = ReadU32(part, 20);

    if (header.magic != kMagic)
        return std::nullopt;

    return header;
}

// The range the header addresses, when it lies inside the part. The bitcode
// begins at &BitcodeHeader + BitcodeOffset, and the bitcode header starts eight
// bytes into the part.
[[nodiscard]] inline std::optional<std::span<const std::uint8_t>> Payload(std::span<const std::uint8_t> part) noexcept
{
    const auto header = Parse(part);
    if (!header)
        return std::nullopt;

    if (header->bitcodeOffset < 16)
        return std::nullopt;

    const std::uint64_t start = 8ull + header->bitcodeOffset;
    const std::uint64_t end = start + header->bitcodeSize;
    if (end > part.size())
        return std::nullopt;

    return part.subspan(static_cast<std::size_t>(start), header->bitcodeSize);
}

// True when the part's payload is an LLVM bitstream, which is what separates a
// DXIL program from the machine code an Xbox container carries in the same part.
[[nodiscard]] inline bool HasBitcode(std::span<const std::uint8_t> part) noexcept
{
    const auto payload = Payload(part);
    if (!payload || payload->size() < 4)
        return false;

    return ReadU32(*payload, 0) == kBitstreamMagic;
}

} // namespace SR::Frontend::DxilProgram
