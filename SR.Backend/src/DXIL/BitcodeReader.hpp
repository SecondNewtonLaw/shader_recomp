#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A pull-style reader over an LLVM bitstream: blocks in, blocks out, and the
// records between them, with the abbreviations the stream defines - inline and the
// block-info table - already decoded. It knows nothing about modules.
namespace SR::Backend::DXIL {

inline constexpr std::uint32_t kBitcodeMagic = 0xDEC04342u; // 'B', 'C', 0xC0, 0xDE

enum class BitcodeEvent
{
    End,
    EnterBlock,
    ExitBlock,
    Record,
    Problem,
};

struct BitcodeItem
{
    BitcodeEvent event = BitcodeEvent::End;
    unsigned blockId = 0;              // EnterBlock
    unsigned codeSize = 0;             // EnterBlock
    unsigned code = 0;                 // Record
    std::vector<std::uint64_t> values; // Record
    std::string problem;               // Problem
};

class BitcodeReader
{
public:
    explicit BitcodeReader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}

    // Reads the magic. Everything else goes through Next.
    [[nodiscard]] bool Start() { return Read(32) == kBitcodeMagic; }

    // The next item, depth first: EnterBlock, the records inside it, ExitBlock.
    // End is returned once the stream is finished.
    [[nodiscard]] BitcodeItem Next();

    // The magic word, for callers that want to check a buffer first.
    [[nodiscard]] static bool IsBitcode(std::span<const std::uint8_t> bytes)
    {
        if (bytes.size() < 4)
            return false;
        const std::uint32_t magic = static_cast<std::uint32_t>(bytes[0]) |
                                    (static_cast<std::uint32_t>(bytes[1]) << 8) |
                                    (static_cast<std::uint32_t>(bytes[2]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[3]) << 24);
        return magic == kBitcodeMagic;
    }

private:
    struct AbbrevOp
    {
        enum class Kind : std::uint8_t
        {
            Literal,
            Fixed,
            Vbr,
            Array,
            Char6,
            Blob,
        };

        Kind kind = Kind::Fixed;
        unsigned value = 0;
    };

    using Abbrev = std::vector<AbbrevOp>;

    struct Frame
    {
        unsigned blockId = 0;
        unsigned codeSize = 2;
        std::vector<Abbrev> abbrevs;
    };

    std::uint32_t Read(unsigned bits);
    std::uint64_t ReadVbr(unsigned bits);
    void Align32();
    [[nodiscard]] bool HasBits(std::size_t bits) const { return m_bit + bits <= m_bytes.size() * 8; }

    bool ReadAbbrev(Abbrev& abbrev, std::string& problem);
    std::uint64_t ReadField(const AbbrevOp& op);
    bool DecodeAbbrev(const Abbrev& abbrev, unsigned& code, std::vector<std::uint64_t>& values);

    std::span<const std::uint8_t> m_bytes;
    std::size_t m_bit = 0;
    bool m_failed = false;
    bool m_started = false;
    bool m_finished = false;
    std::vector<Frame> m_frames;
    // Abbreviations the block-info block defines for other blocks.
    std::map<unsigned, std::vector<Abbrev>> m_blockInfo;
    unsigned m_blockInfoBid = 0;
};

} // namespace SR::Backend::DXIL
