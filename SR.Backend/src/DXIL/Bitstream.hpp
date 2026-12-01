#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <utility>
#include <vector>

#include "BitcodeReader.hpp"

// The LLVM bitstream writer, as LLVM 3.7 lays it out. Shared by the module writer,
// which builds a module from the IR, and the transcoder, which copies an existing
// module while replacing a record.
namespace SR::Backend::DXIL {

// kBitcodeMagic lives in BitcodeReader.hpp, which this shares a namespace with.

enum : unsigned
{
    kEndBlock = 0,
    kEnterSubblock = 1,
    kUnabbrevRecord = 3,
    kBlockIdWidth = 8,
    kCodeLenWidth = 4,
    kRecordWidth = 6,
};

class Bitstream
{
public:
    Bitstream() { m_words.push_back(kBitcodeMagic); }

    void EnterBlock(unsigned id, unsigned codeSize)
    {
        Emit(kEnterSubblock, m_codeSize);
        EmitVbr(id, kBlockIdWidth);
        EmitVbr(codeSize, kCodeLenWidth);
        FlushToWord();

        // The length is a placeholder until the block is closed: it counts the
        // words that follow the length word itself.
        m_scopes.push_back(Scope{m_codeSize, m_words.size()});
        m_words.push_back(0);
        m_codeSize = codeSize;
    }

    void EndBlock()
    {
        Emit(kEndBlock, m_codeSize);
        FlushToWord();

        const Scope scope = m_scopes.back();
        m_scopes.pop_back();
        m_words[scope.sizeWord] = static_cast<std::uint32_t>(m_words.size() - scope.sizeWord - 1);
        m_codeSize = scope.codeSize;
    }

    void Record(unsigned code, const std::vector<std::uint64_t>& values)
    {
        Emit(kUnabbrevRecord, m_codeSize);
        EmitVbr(code, kRecordWidth);
        EmitVbr(static_cast<unsigned>(values.size()), kRecordWidth);
        for (const std::uint64_t value : values)
            EmitVbr64(value, kRecordWidth);
    }

    void Record(unsigned code, std::initializer_list<std::uint64_t> values)
    {
        Record(code, std::vector<std::uint64_t>(values));
    }

    // A string is a record of its characters.
    void StringRecord(unsigned code, std::string_view text)
    {
        std::vector<std::uint64_t> values(text.begin(), text.end());
        Record(code, values);
    }

    std::vector<std::uint8_t> Take()
    {
        FlushToWord();
        std::vector<std::uint8_t> bytes;
        bytes.reserve(m_words.size() * 4);
        for (const std::uint32_t word : m_words)
        {
            bytes.push_back(static_cast<std::uint8_t>(word & 0xFF));
            bytes.push_back(static_cast<std::uint8_t>((word >> 8) & 0xFF));
            bytes.push_back(static_cast<std::uint8_t>((word >> 16) & 0xFF));
            bytes.push_back(static_cast<std::uint8_t>((word >> 24) & 0xFF));
        }
        return bytes;
    }

private:
    struct Scope
    {
        unsigned codeSize = 2;
        std::size_t sizeWord = 0;
    };

    void Emit(std::uint32_t value, unsigned bits)
    {
        m_current |= value << m_bit;
        if (m_bit + bits < 32)
        {
            m_bit += bits;
            return;
        }

        m_words.push_back(m_current);
        m_current = m_bit ? value >> (32 - m_bit) : 0;
        m_bit = (m_bit + bits) & 31;
    }

    void EmitVbr(std::uint32_t value, unsigned bits)
    {
        const std::uint32_t threshold = 1u << (bits - 1);
        while (value >= threshold)
        {
            Emit((value & (threshold - 1)) | threshold, bits);
            value >>= bits - 1;
        }
        Emit(value, bits);
    }

    void EmitVbr64(std::uint64_t value, unsigned bits)
    {
        const std::uint32_t threshold = 1u << (bits - 1);
        while (value >= threshold)
        {
            Emit((static_cast<std::uint32_t>(value) & (threshold - 1)) | threshold, bits);
            value >>= bits - 1;
        }
        Emit(static_cast<std::uint32_t>(value), bits);
    }

    void FlushToWord()
    {
        if (m_bit)
        {
            m_words.push_back(m_current);
            m_bit = 0;
            m_current = 0;
        }
    }

    std::vector<std::uint32_t> m_words;
    std::uint32_t m_current = 0;
    unsigned m_bit = 0;
    unsigned m_codeSize = 2;
    std::vector<Scope> m_scopes;
};

} // namespace SR::Backend::DXIL
