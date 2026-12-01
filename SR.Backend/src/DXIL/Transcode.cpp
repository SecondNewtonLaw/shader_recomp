#include "Transcode.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "Bitstream.hpp"

// A bitstream that reads a module and writes it back record by record. It is not a
// module reader: nothing here interprets a type or an instruction, which is why a
// construct DXIL forbids survives the copy and is still reported by the validator.

namespace SR::Backend::DXIL {
namespace {

constexpr unsigned kDefineAbbrev = 2;
constexpr unsigned kBlockInfoBlock = 0;
constexpr unsigned kModuleBlock = 8;
constexpr unsigned kMetadataBlock = 15;

constexpr unsigned kBlockInfoSetBid = 1;
constexpr unsigned kModuleCodeTriple = 2;
constexpr unsigned kMdName = 4;
constexpr unsigned kMdNamedNode = 10;
constexpr unsigned kFirstApplicationAbbrev = 4;
constexpr unsigned kMaxDepth = 16;

// LLVM's six-bit character alphabet, the order BitCodeAbbrevOp::isChar6 uses.
constexpr std::string_view kChar6 = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._";

Diagnostic MakeError(std::string code, std::string message)
{
    return Diagnostic::Error(std::move(code), std::move(message), 0);
}

class BitReader
{
public:
    explicit BitReader(std::span<const std::uint8_t> bytes) : m_bytes(bytes) {}

    std::uint32_t Read(unsigned bits)
    {
        std::uint32_t value = 0;
        for (unsigned index = 0; index < bits; ++index)
        {
            const std::size_t byte = m_bit >> 3;
            if (byte >= m_bytes.size())
            {
                m_failed = true;
                return value;
            }
            value |= static_cast<std::uint32_t>((m_bytes[byte] >> (m_bit & 7)) & 1) << index;
            ++m_bit;
        }
        return value;
    }

    std::uint64_t ReadVbr(unsigned bits)
    {
        std::uint64_t value = 0;
        unsigned shift = 0;
        for (;;)
        {
            const std::uint32_t piece = Read(bits);
            if (m_failed)
                return value;
            value |= static_cast<std::uint64_t>(piece & ((1u << (bits - 1)) - 1)) << shift;
            if ((piece >> (bits - 1)) == 0)
                return value;
            shift += bits - 1;
            if (shift > 63)
            {
                m_failed = true;
                return value;
            }
        }
    }

    void Align32() { m_bit = (m_bit + 31) & ~static_cast<std::size_t>(31); }

    [[nodiscard]] bool HasBits(std::size_t bits) const { return m_bit + bits <= m_bytes.size() * 8; }

    [[nodiscard]] bool Failed() const { return m_failed; }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_bit = 0;
    bool m_failed = false;
};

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

class Transcoder
{
public:
    Transcoder(std::span<const std::uint8_t> bitcode, const TranscodeOptions& options)
        : m_in(bitcode), m_options(options)
    {
    }

    Result<std::vector<std::uint8_t>> Run()
    {
        if (m_in.Read(32) != kBitcodeMagic)
            return std::unexpected(MakeError("SR-DXIL-040", "the program part is not an LLVM bitstream"));

        Walk(/*depth=*/0, /*id=*/0, /*emit=*/true);

        if (!m_problem.empty())
            return std::unexpected(MakeError("SR-DXIL-041", m_problem));
        if (m_in.Failed())
            return std::unexpected(MakeError("SR-DXIL-042", "the bitstream ends inside a record"));

        return m_out.Take();
    }

private:
    // Reads one block whose header has already been consumed, writing it out when
    // asked, until its END_BLOCK.
    void Walk(unsigned depth, unsigned id, bool emit)
    {
        if (depth > kMaxDepth)
        {
            m_problem = "the bitstream nests deeper than the transcoder follows";
            return;
        }

        const unsigned codeSize = m_codeSize;
        std::vector<Abbrev> abbrevs;
        if (const auto it = m_blockInfo.find(id); it != m_blockInfo.end())
            abbrevs = it->second;

        // The module states the triple we were asked for, before anything else, so
        // a module without one gains it and a module with one has it replaced.
        if (id == kModuleBlock && emit)
            m_out.StringRecord(kModuleCodeTriple, m_options.triple);

        bool skipNamedNode = false;

        while (!m_in.Failed() && m_problem.empty())
        {
            // Past the last block the stream is padding; the outermost walk simply
            // runs out of bits.
            if (depth == 0 && !m_in.HasBits(codeSize))
                return;

            const unsigned code = m_in.Read(codeSize);
            if (m_in.Failed())
                return;

            if (code == kEndBlock)
            {
                m_in.Align32();
                if (emit && depth > 0)
                    m_out.EndBlock();
                return;
            }

            if (code == kEnterSubblock)
            {
                const unsigned child = static_cast<unsigned>(m_in.ReadVbr(kBlockIdWidth));
                const unsigned childCodeSize = static_cast<unsigned>(m_in.ReadVbr(kCodeLenWidth));
                m_in.Align32();
                (void)m_in.Read(32); // the block's length, which the writer recomputes

                const bool childEmit = emit && child != kBlockInfoBlock;
                if (childEmit)
                    m_out.EnterBlock(child, childCodeSize);

                const unsigned previous = m_codeSize;
                m_codeSize = childCodeSize;
                Walk(depth + 1, child, childEmit);
                m_codeSize = previous;
                continue;
            }

            if (code == kDefineAbbrev)
            {
                Abbrev abbrev;
                if (!ReadAbbrev(abbrev))
                    return;
                if (id == kBlockInfoBlock)
                    m_blockInfo[m_blockInfoBid].push_back(std::move(abbrev));
                else
                    abbrevs.push_back(std::move(abbrev));
                continue;
            }

            unsigned recordCode = 0;
            std::vector<std::uint64_t> values;
            if (code == kUnabbrevRecord)
            {
                recordCode = static_cast<unsigned>(m_in.ReadVbr(kRecordWidth));
                const auto count = static_cast<unsigned>(m_in.ReadVbr(kRecordWidth));
                for (unsigned index = 0; index < count && !m_in.Failed(); ++index)
                    values.push_back(m_in.ReadVbr(kRecordWidth));
            }
            else
            {
                if (code < kFirstApplicationAbbrev || code - kFirstApplicationAbbrev >= abbrevs.size())
                {
                    m_problem = "a record uses an abbreviation that was never defined";
                    return;
                }
                if (!DecodeAbbrev(abbrevs[code - kFirstApplicationAbbrev], recordCode, values))
                    return;
            }

            if (m_in.Failed())
                return;

            if (id == kBlockInfoBlock)
            {
                if (recordCode == kBlockInfoSetBid && !values.empty())
                    m_blockInfoBid = static_cast<unsigned>(values.front());
                continue;
            }

            if (!emit)
                continue;

            // The triple is replaced rather than copied.
            if (id == kModuleBlock && recordCode == kModuleCodeTriple)
                continue;

            if (id == kMetadataBlock)
            {
                if (skipNamedNode)
                {
                    skipNamedNode = false;
                    if (recordCode == kMdNamedNode)
                        continue;
                }

                if (recordCode == kMdName && m_options.dropXboxMetadata)
                {
                    std::string name;
                    name.reserve(values.size());
                    for (const std::uint64_t character : values)
                        name.push_back(static_cast<char>(character));
                    if (name.rfind("xbox.", 0) == 0)
                    {
                        // The name and the node that follows it go together.
                        skipNamedNode = true;
                        continue;
                    }
                }
            }

            m_out.Record(recordCode, values);
        }
    }

    bool ReadAbbrev(Abbrev& abbrev)
    {
        const auto count = static_cast<unsigned>(m_in.ReadVbr(5));
        for (unsigned index = 0; index < count && !m_in.Failed(); ++index)
        {
            AbbrevOp op;
            if (m_in.Read(1) != 0)
            {
                op.kind = AbbrevOp::Kind::Literal;
                op.value = static_cast<unsigned>(m_in.ReadVbr(8));
            }
            else
            {
                switch (m_in.Read(3))
                {
                case 1:
                    op.kind = AbbrevOp::Kind::Fixed;
                    op.value = static_cast<unsigned>(m_in.ReadVbr(5));
                    break;
                case 2:
                    op.kind = AbbrevOp::Kind::Vbr;
                    op.value = static_cast<unsigned>(m_in.ReadVbr(5));
                    break;
                case 3:
                    op.kind = AbbrevOp::Kind::Array;
                    break;
                case 4:
                    op.kind = AbbrevOp::Kind::Char6;
                    break;
                case 5:
                    op.kind = AbbrevOp::Kind::Blob;
                    break;
                default:
                    m_problem = "an abbreviation uses an encoding the transcoder does not know";
                    return false;
                }
            }
            abbrev.push_back(op);
        }
        return !m_in.Failed();
    }

    std::uint64_t ReadField(const AbbrevOp& op)
    {
        switch (op.kind)
        {
        case AbbrevOp::Kind::Fixed:
            return m_in.Read(op.value);
        case AbbrevOp::Kind::Vbr:
            return m_in.ReadVbr(op.value);
        case AbbrevOp::Kind::Char6:
        {
            const unsigned index = m_in.Read(6);
            return index < kChar6.size() ? static_cast<std::uint64_t>(kChar6[index]) : 0;
        }
        default:
            return 0;
        }
    }

    bool DecodeAbbrev(const Abbrev& abbrev, unsigned& code, std::vector<std::uint64_t>& values)
    {
        values.clear();
        for (std::size_t index = 0; index < abbrev.size(); ++index)
        {
            const AbbrevOp& op = abbrev[index];
            if (op.kind == AbbrevOp::Kind::Literal)
            {
                if (index == 0)
                    code = op.value;
                else
                    values.push_back(op.value);
                continue;
            }

            if (op.kind == AbbrevOp::Kind::Array)
            {
                // An array states its element count as a VBR6, then the elements.
                const auto count = static_cast<unsigned>(m_in.ReadVbr(kRecordWidth));
                if (index + 1 >= abbrev.size())
                {
                    m_problem = "an array abbreviation has no element encoding";
                    return false;
                }
                const AbbrevOp element = abbrev[++index];
                for (unsigned elementIndex = 0; elementIndex < count && !m_in.Failed(); ++elementIndex)
                    values.push_back(ReadField(element));
                continue;
            }

            if (op.kind == AbbrevOp::Kind::Blob)
            {
                m_problem = "the module carries an inline blob, which the transcoder does not copy";
                return false;
            }

            values.push_back(ReadField(op));
        }

        return !m_in.Failed();
    }

    BitReader m_in;
    const TranscodeOptions& m_options;
    Bitstream m_out;
    unsigned m_codeSize = 2;
    unsigned m_blockInfoBid = 0;
    std::map<unsigned, std::vector<Abbrev>> m_blockInfo;
    std::string m_problem;
};

} // namespace

Result<std::vector<std::uint8_t>> TranscodeModule(std::span<const std::uint8_t> bitcode,
                                                  const TranscodeOptions& options)
{
    Transcoder transcoder(bitcode, options);
    return transcoder.Run();
}

} // namespace SR::Backend::DXIL
