#include "BitcodeReader.hpp"

#include <utility>

namespace SR::Backend::DXIL {
namespace {

constexpr unsigned kEndBlock = 0;
constexpr unsigned kEnterSubblock = 1;
constexpr unsigned kDefineAbbrev = 2;
constexpr unsigned kUnabbrevRecord = 3;
constexpr unsigned kBlockIdWidth = 8;
constexpr unsigned kCodeLenWidth = 4;
constexpr unsigned kRecordWidth = 6;
constexpr unsigned kFirstApplicationAbbrev = 4;
constexpr unsigned kBlockInfoBlock = 0;
constexpr unsigned kBlockInfoSetBid = 1;
constexpr unsigned kMaxDepth = 32;

// LLVM's six-bit character alphabet, the order BitCodeAbbrevOp::isChar6 uses.
constexpr std::string_view kChar6 = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._";

} // namespace

std::uint32_t BitcodeReader::Read(unsigned bits)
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

std::uint64_t BitcodeReader::ReadVbr(unsigned bits)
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

void BitcodeReader::Align32()
{
    m_bit = (m_bit + 31) & ~static_cast<std::size_t>(31);
}

bool BitcodeReader::ReadAbbrev(Abbrev& abbrev, std::string& problem)
{
    const auto count = static_cast<unsigned>(ReadVbr(5));
    for (unsigned index = 0; index < count && !m_failed; ++index)
    {
        AbbrevOp op;
        if (Read(1) != 0)
        {
            op.kind = AbbrevOp::Kind::Literal;
            op.value = static_cast<unsigned>(ReadVbr(8));
        }
        else
        {
            switch (Read(3))
            {
            case 1:
                op.kind = AbbrevOp::Kind::Fixed;
                op.value = static_cast<unsigned>(ReadVbr(5));
                break;
            case 2:
                op.kind = AbbrevOp::Kind::Vbr;
                op.value = static_cast<unsigned>(ReadVbr(5));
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
                problem = "an abbreviation uses an encoding the reader does not know";
                return false;
            }
        }
        abbrev.push_back(op);
    }
    return !m_failed;
}

std::uint64_t BitcodeReader::ReadField(const AbbrevOp& op)
{
    switch (op.kind)
    {
    case AbbrevOp::Kind::Fixed:
        return Read(op.value);
    case AbbrevOp::Kind::Vbr:
        return ReadVbr(op.value);
    case AbbrevOp::Kind::Char6:
    {
        const unsigned index = Read(6);
        return index < kChar6.size() ? static_cast<std::uint64_t>(kChar6[index]) : 0;
    }
    default:
        return 0;
    }
}

bool BitcodeReader::DecodeAbbrev(const Abbrev& abbrev, unsigned& code, std::vector<std::uint64_t>& values)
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
            const auto count = static_cast<unsigned>(ReadVbr(kRecordWidth));
            if (index + 1 >= abbrev.size())
            {
                m_failed = true;
                return false;
            }
            const AbbrevOp element = abbrev[++index];
            for (unsigned elementIndex = 0; elementIndex < count && !m_failed; ++elementIndex)
                values.push_back(ReadField(element));
            continue;
        }

        if (op.kind == AbbrevOp::Kind::Blob)
        {
            // Blobs are always the last field and are padded to a word.
            const auto count = static_cast<unsigned>(ReadVbr(kRecordWidth));
            Align32();
            m_bit += static_cast<std::size_t>(count) * 8;
            Align32();
            continue;
        }

        values.push_back(ReadField(op));
    }

    return !m_failed;
}

BitcodeItem BitcodeReader::Next()
{
    BitcodeItem item;

    if (!m_started)
    {
        m_started = true;
        m_frames.push_back(Frame{0, 2, {}});
    }

    while (!m_failed)
    {
        if (m_frames.empty())
        {
            m_finished = true;
            return item;
        }

        const Frame& frame = m_frames.back();

        // Past the last block the stream is padding; a top-level frame simply runs
        // out of bits.
        if (m_frames.size() == 1 && !HasBits(frame.codeSize))
        {
            m_frames.clear();
            m_finished = true;
            return item;
        }

        const unsigned code = Read(frame.codeSize);
        if (m_failed)
        {
            item.event = BitcodeEvent::Problem;
            item.problem = "the bitstream ends inside a record";
            return item;
        }

        if (code == kEndBlock)
        {
            Align32();
            const unsigned blockId = frame.blockId;
            m_frames.pop_back();
            if (m_frames.empty())
            {
                m_finished = true;
                return item;
            }
            item.event = BitcodeEvent::ExitBlock;
            item.blockId = blockId;
            return item;
        }

        if (code == kEnterSubblock)
        {
            const unsigned blockId = static_cast<unsigned>(ReadVbr(kBlockIdWidth));
            const unsigned codeSize = static_cast<unsigned>(ReadVbr(kCodeLenWidth));
            Align32();
            (void)Read(32); // the block's length, which the records themselves delimit

            if (m_frames.size() >= kMaxDepth)
            {
                item.event = BitcodeEvent::Problem;
                item.problem = "the bitstream nests deeper than the reader follows";
                return item;
            }

            Frame child{blockId, codeSize, {}};
            if (blockId != kBlockInfoBlock)
            {
                if (const auto it = m_blockInfo.find(blockId); it != m_blockInfo.end())
                    child.abbrevs = it->second;
            }
            m_frames.push_back(std::move(child));

            item.event = BitcodeEvent::EnterBlock;
            item.blockId = blockId;
            item.codeSize = codeSize;
            return item;
        }

        if (code == kDefineAbbrev)
        {
            Abbrev abbrev;
            std::string problem;
            if (!ReadAbbrev(abbrev, problem))
            {
                item.event = BitcodeEvent::Problem;
                item.problem = problem.empty() ? "truncated abbreviation" : problem;
                return item;
            }

            Frame& target = m_frames.back();
            if (target.blockId == kBlockInfoBlock)
                m_blockInfo[m_blockInfoBid].push_back(std::move(abbrev));
            else
                target.abbrevs.push_back(std::move(abbrev));
            continue;
        }

        unsigned recordCode = 0;
        std::vector<std::uint64_t> values;
        if (code == kUnabbrevRecord)
        {
            recordCode = static_cast<unsigned>(ReadVbr(kRecordWidth));
            const auto count = static_cast<unsigned>(ReadVbr(kRecordWidth));
            for (unsigned index = 0; index < count && !m_failed; ++index)
                values.push_back(ReadVbr(kRecordWidth));
        }
        else
        {
            if (code < kFirstApplicationAbbrev || code - kFirstApplicationAbbrev >= frame.abbrevs.size())
            {
                item.event = BitcodeEvent::Problem;
                item.problem = "a record uses an abbreviation that was never defined";
                return item;
            }
            if (!DecodeAbbrev(frame.abbrevs[code - kFirstApplicationAbbrev], recordCode, values))
            {
                item.event = BitcodeEvent::Problem;
                item.problem = "the bitstream ends inside a record";
                return item;
            }
        }

        if (m_failed)
        {
            item.event = BitcodeEvent::Problem;
            item.problem = "the bitstream ends inside a record";
            return item;
        }

        // Block info only defines abbreviations: record which block the next
        // abbreviations belong to and pass nothing on.
        if (frame.blockId == kBlockInfoBlock)
        {
            if (recordCode == kBlockInfoSetBid && !values.empty())
                m_blockInfoBid = static_cast<unsigned>(values.front());
            continue;
        }

        item.event = BitcodeEvent::Record;
        item.blockId = frame.blockId;
        item.code = recordCode;
        item.values = std::move(values);
        return item;
    }

    item.event = BitcodeEvent::Problem;
    if (item.problem.empty())
        item.problem = "the bitstream could not be read";
    return item;
}

} // namespace SR::Backend::DXIL
