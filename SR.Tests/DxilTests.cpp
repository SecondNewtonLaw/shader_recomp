#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "SR/Backend/DXIL/IR.hpp"
#include "SR/Backend/DXIL/Lower.hpp"
#include "SR/Frontend/Container/DxbcContainer.hpp"
#include "SR/Frontend/MasterReader.hpp"
#include "SR/Frontend/Readers/DxilReader.hpp"
#include "SR/Frontend/Arch/Gfx/GfxLifter.hpp"

namespace {

std::vector<std::uint8_t> ReadFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return {};
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

std::filesystem::path Fixture(const char* name)
{
    return std::filesystem::path(SR_CORPUS_ROOT) / "gfx1030" / name;
}

std::uint32_t ReadU16(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return static_cast<std::uint32_t>(bytes[offset]) | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8);
}

std::uint32_t ReadU32(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return static_cast<std::uint32_t>(bytes[offset]) | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<std::uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

std::string ReadFourCC(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return std::string(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                       bytes.begin() + static_cast<std::ptrdiff_t>(offset) + 4);
}

// The loop fixture, lifted to the IL, or nothing when the corpus is absent.
std::optional<SR::IL::Module> LiftLoop()
{
    const auto bytes = ReadFile(Fixture("loop.hsaco"));
    if (bytes.empty())
        return std::nullopt;

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    if (!shader)
        return std::nullopt;
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        return std::nullopt;
    return std::move(*module);
}

} // namespace

TEST_CASE("the DXIL wrapper prints a function with its metadata", "[dxil]")
{
    using namespace SR::Backend::DXIL;

    Program program;
    Function* function = program.AddFunction("main", TypeId::Void);

    // The shape the backend uses: build an instruction, push it, then name it as an
    // operand of the next one.
    const Value left = Value::ConstantInt(2, TypeId::I32);
    const Value right = Value::ConstantInt(3, TypeId::I32);
    const auto sum = Instructions::Create(InstructionId::Add, left, right);
    function->instructions.push_back(sum);

    const auto isBigger = Instructions::Compare(InstructionId::ICmp, "ugt", sum, left);
    function->instructions.push_back(isBigger);

    const auto threadId = Instructions::Call("dx.op.threadId.i32", TypeId::I32,
                                             Value::ConstantInt(1, TypeId::I32),
                                             Value::ConstantInt(0, TypeId::I32));
    function->instructions.push_back(threadId);

    function->instructions.push_back(Instructions::Create(InstructionId::Ret));

    const std::string text = program.Print();

    // The triple states the stage and the shader model the module declares.
    REQUIRE(text.find("target triple = \"dxil-pc-shadermodel6.0-compute\"") != std::string::npos);
    REQUIRE(text.find("define void @main()") != std::string::npos);
    REQUIRE(text.find("%0 = add i32 2, 3") != std::string::npos);
    REQUIRE(text.find("%1 = icmp ugt i32 %0, 2") != std::string::npos);
    REQUIRE(text.find("%2 = call i32 @dx.op.threadId.i32(i32 1, i32 0)") != std::string::npos);
    REQUIRE(text.find("declare i32 @dx.op.threadId.i32(i32, i32)") != std::string::npos);
    REQUIRE(text.find("!dx.shaderModel = !{!1}") != std::string::npos);
    // The entry point names the function itself, its name, its signature, its
    // resources and its properties.
    REQUIRE(text.find("!2 = !{void ()* @main, !\"main\", null, null, !3}") != std::string::npos);
    REQUIRE(text.find("!3 = !{i32 4, !4}") != std::string::npos);
}

TEST_CASE("a lifted compute shader lowers to DXIL text", "[dxil]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("loop.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the loop fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());

    const auto text = SR::Backend::DXIL::LowerToText(*module);
    std::string lowerError;
    if (!text)
        lowerError = SR::ToString(text.error());
    INFO(lowerError);
    REQUIRE(text.has_value());

    // The entry point, the thread id calls the module makes, and the metadata a
    // compute shader needs.
    REQUIRE(text->find("define void @main()") != std::string::npos);
    REQUIRE(text->find("@dx.op.threadId.i32") != std::string::npos);
    REQUIRE(text->find("!dx.entryPoints") != std::string::npos);
    REQUIRE(text->find("!\"cs\"") != std::string::npos);
    // A branch condition is a predicate, whatever width the slot holding it has.
    REQUIRE(text->find("br i1") != std::string::npos);
#endif
}

TEST_CASE("a compute module lowers to a DXBC container", "[dxil]")
{
    const auto module = LiftLoop();
    if (!module)
    {
        SUCCEED("the loop fixture is not present or does not lift");
        return;
    }

    const SR::Backend::DXIL::ContainerOptions options;
    const auto blob = SR::Backend::DXIL::LowerToContainer(*module, options);
    std::string error;
    if (!blob)
        error = SR::ToString(blob.error());
    INFO(error);
    REQUIRE(blob.has_value());

    const auto& bytes = *blob;

    // The header D3D12 reads first: the fourcc, the version, the size it states
    // and a part table of one entry.
    REQUIRE(bytes.size() > 36);
    REQUIRE(ReadFourCC(bytes, 0) == "DXBC");
    REQUIRE(ReadU16(bytes, 20) == 1);
    REQUIRE(ReadU16(bytes, 22) == 0);
    REQUIRE(ReadU32(bytes, 24) == bytes.size());
    REQUIRE(ReadU32(bytes, 28) == 1);

    const std::size_t part = ReadU32(bytes, 32);
    REQUIRE(part == 36);
    REQUIRE(ReadFourCC(bytes, part) == "DXIL");
    const std::uint32_t partSize = ReadU32(bytes, part + 4);
    REQUIRE(part + 8 + partSize == bytes.size());

    // DxilProgramHeader: compute 6.0, the program size in words, then the
    // bitcode header whose offset is its own size.
    const std::size_t header = part + 8;
    REQUIRE(ReadU32(bytes, header) == 0x00050060u);
    REQUIRE(ReadU32(bytes, header + 4) * 4 == partSize);
    REQUIRE(ReadFourCC(bytes, header + 8) == "DXIL");
    REQUIRE(ReadU32(bytes, header + 12) == 0x100);
    REQUIRE(ReadU32(bytes, header + 16) == 16);

    const std::uint32_t bitcodeSize = ReadU32(bytes, header + 20);
    REQUIRE(bitcodeSize > 0);
    REQUIRE(bitcodeSize % 4 == 0);

    // The bitcode starts at &BitcodeHeader + BitcodeOffset, with LLVM's magic.
    const std::size_t bitcode = header + 8 + 16;
    REQUIRE(bitcode + bitcodeSize <= bytes.size());
    REQUIRE(ReadU32(bytes, bitcode) == 0xDEC04342u);
}

TEST_CASE("the container reads back through the container reader", "[dxil]")
{
    const auto module = LiftLoop();
    if (!module)
    {
        SUCCEED("the loop fixture is not present or does not lift");
        return;
    }

    const SR::Backend::DXIL::ContainerOptions options;
    const auto blob = SR::Backend::DXIL::LowerToContainer(*module, options);
    REQUIRE(blob.has_value());

    const auto container = SR::Frontend::DxbcContainer::Parse(*blob);
    REQUIRE(container.has_value());
    REQUIRE(container->Find("DXIL") != nullptr);

    const auto shader = SR::Frontend::DxilReader{}.Read(*blob);
    std::string error;
    if (!shader)
        error = SR::ToString(shader.error());
    INFO(error);
    REQUIRE(shader.has_value());

    REQUIRE(shader->stage == SR::IL::Stage::Compute);
    REQUIRE(shader->programVersion == 0x00050060u);
    REQUIRE(shader->shaderModel == 0x0060u);
    REQUIRE(shader->rawBytecode.size() > 4);
    REQUIRE(shader->rawBytecode[0] == 'B');
    REQUIRE(shader->rawBytecode[1] == 'C');
    REQUIRE(shader->rawBytecode[2] == 0xC0);
    REQUIRE(shader->rawBytecode[3] == 0xDE);
}

TEST_CASE("the shader model is mapped into the container and refused above the range", "[dxil]")
{
    const auto module = LiftLoop();
    if (!module)
    {
        SUCCEED("the loop fixture is not present or does not lift");
        return;
    }

    SR::Backend::DXIL::ContainerOptions options;
    options.shaderModel = 66;
    const auto later = SR::Backend::DXIL::LowerToContainer(*module, options);
    REQUIRE(later.has_value());

    // 6.6 states both the program version and the DXIL version it targets.
    const std::size_t part = ReadU32(*later, 32);
    REQUIRE(ReadU32(*later, part + 8) == 0x00050066u);
    REQUIRE(ReadU32(*later, part + 20) == 0x106);

    options.shaderModel = 69;
    const auto refused = SR::Backend::DXIL::LowerToContainer(*module, options);
    REQUIRE_FALSE(refused.has_value());
    REQUIRE(refused.error().code == "SR-DXIL-020");
}

TEST_CASE("a console DXIL container is read as DXIL, not as machine code", "[dxil]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // A retail compute shader dumped from the console: a DXBC container whose DXIL
    // part holds an XDAT block and whose STAT part repeats the program. The
    // machine-code reader looks for XDAT and would claim it, so this pins which
    // reader wins and which part the bitcode comes from.
    const auto bytes = ReadFile(std::filesystem::path(SR_CORPUS_ROOT) / "compiled" / "dxil" / "xbox" /
                                "compute_partitioned_header.dxil");
    if (bytes.empty())
    {
        SUCCEED("the console fixture is not present");
        return;
    }

    const auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    std::string error;
    if (!shader)
        error = SR::ToString(shader.error());
    INFO(error);
    REQUIRE(shader.has_value());

    // Not the XDAT machine-code container: the program header addresses an LLVM
    // bitstream, which is what DXIL is.
    REQUIRE(shader->format == SR::Frontend::BinaryFormat::Dxil);
    REQUIRE(shader->stage == SR::IL::Stage::Compute);
    REQUIRE(shader->programVersion == 0x00050065u);
    REQUIRE(shader->shaderModel == 0x0065u);

    // The DXIL part's program header addresses the module with the entry point in
    // it; the STAT part holds a declaration-only copy. The one with code wins.
    REQUIRE(shader->rawBytecode.size() == 2028u);
    REQUIRE(shader->rawBytecode[0] == 'B');
    REQUIRE(shader->rawBytecode[1] == 'C');
    REQUIRE(shader->rawBytecode[2] == 0xC0);
    REQUIRE(shader->rawBytecode[3] == 0xDE);
#endif
}
