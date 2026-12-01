#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "SR/Backend/DXIL/IR.hpp"
#include "SR/Backend/DXIL/Lower.hpp"
#include "SR/Frontend/MasterReader.hpp"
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

    REQUIRE(text.find("target triple = \"dxil-ms-dx\"") != std::string::npos);
    REQUIRE(text.find("define void @main()") != std::string::npos);
    REQUIRE(text.find("%0 = add i32 2, 3") != std::string::npos);
    REQUIRE(text.find("%1 = icmp ugt i32 %0, 2") != std::string::npos);
    REQUIRE(text.find("%2 = call i32 @dx.op.threadId.i32(i32 1, i32 0)") != std::string::npos);
    REQUIRE(text.find("declare i32 @dx.op.threadId.i32(i32, i32)") != std::string::npos);
    REQUIRE(text.find("!dx.shaderModel = !{!2}") != std::string::npos);
    REQUIRE(text.find("!3 = !{i32 5, ptr @main, !\"main\", ptr null, ptr null}") != std::string::npos);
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
