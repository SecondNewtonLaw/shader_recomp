#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d12.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "SR/Backend/DXIL/IR.hpp"
#include "SR/Backend/DXIL/Lower.hpp"
#include "SR/Backend/DXIL/Parse.hpp"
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

// The offset of a part's header, or zero when the container does not carry it.
std::size_t FindPart(const std::vector<std::uint8_t>& bytes, std::string_view fourcc)
{
    const std::uint32_t count = ReadU32(bytes, 28);
    for (std::uint32_t index = 0; index < count; ++index)
    {
        const std::size_t offset = ReadU32(bytes, 32 + 4 * index);
        if (ReadFourCC(bytes, offset) == fourcc)
            return offset;
    }
    return 0;
}

std::string PartBody(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    const std::uint32_t size = ReadU32(bytes, offset + 4);
    return std::string(bytes.begin() + static_cast<std::ptrdiff_t>(offset) + 8,
                       bytes.begin() + static_cast<std::ptrdiff_t>(offset) + 8 + size);
}

// The loop fixture, lifted to the IL, or nothing when the corpus is absent.
// The function a module defines, by the name its entry point states.
const SR::Backend::DXIL::DxilFunction* FindDefined(const SR::Backend::DXIL::ParsedModule& module,
                                                   const std::string& name)
{
    for (const auto& function : module.functions)
    {
        if (function.name == name && !function.declaration)
            return &function;
    }
    return nullptr;
}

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

#if defined(_WIN32)
// What the runtime does with a shader bytecode blob: a device, an empty root
// signature, and CreateComputePipelineState. A missing device is reported
// separately so a test skips instead of claiming the container was refused.
struct PipelineCreation
{
    bool deviceAvailable = false;
    HRESULT result = E_FAIL;
};

PipelineCreation CreateComputePipeline(const std::vector<std::uint8_t>& container,
                                        bool vaBinding = false)
{
    PipelineCreation creation;

    ID3D12Device* device = nullptr;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) ||
        device == nullptr)
        return creation;
    creation.deviceAvailable = true;

    // The console bindings the module already names, plus the two the VA pass adds:
    // space0 b0/t0/u0 and space15 t0/u0..u4095.
    D3D12_DESCRIPTOR_RANGE srvRange{};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 1;
    D3D12_DESCRIPTOR_RANGE uavRange{};
    uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uavRange.NumDescriptors = 1;
    D3D12_DESCRIPTOR_RANGE tableRange{};
    tableRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    tableRange.NumDescriptors = 1;
    tableRange.BaseShaderRegister = 0;
    tableRange.RegisterSpace = 15;
    D3D12_DESCRIPTOR_RANGE vaUavRange{};
    vaUavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    vaUavRange.NumDescriptors = 4096;
    vaUavRange.BaseShaderRegister = 0;
    vaUavRange.RegisterSpace = 15;

    D3D12_ROOT_PARAMETER parameters[5]{};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    parameters[0].Descriptor.ShaderRegister = 0;
    parameters[0].Descriptor.RegisterSpace = 0;
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[1].DescriptorTable.NumDescriptorRanges = 1;
    parameters[1].DescriptorTable.pDescriptorRanges = &srvRange;
    parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[2].DescriptorTable.NumDescriptorRanges = 1;
    parameters[2].DescriptorTable.pDescriptorRanges = &uavRange;
    parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[3].DescriptorTable.NumDescriptorRanges = 1;
    parameters[3].DescriptorTable.pDescriptorRanges = &tableRange;
    parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[4].DescriptorTable.NumDescriptorRanges = 1;
    parameters[4].DescriptorTable.pDescriptorRanges = &vaUavRange;

    D3D12_VERSIONED_ROOT_SIGNATURE_DESC description{};
    description.Version = D3D_ROOT_SIGNATURE_VERSION_1_0;
    description.Desc_1_0.NumParameters = vaBinding ? 5 : 0;
    description.Desc_1_0.pParameters = vaBinding ? parameters : nullptr;
    description.Desc_1_0.NumStaticSamplers = 0;
    description.Desc_1_0.Flags = vaBinding ? D3D12_ROOT_SIGNATURE_FLAG_NONE
                                           : D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ID3DBlob* serialized = nullptr;
    ID3DBlob* errors = nullptr;
    HRESULT hr = D3D12SerializeVersionedRootSignature(&description, &serialized, &errors);
    if (errors != nullptr)
        errors->Release();
    if (FAILED(hr) || serialized == nullptr)
    {
        device->Release();
        return creation;
    }

    ID3D12RootSignature* rootSignature = nullptr;
    hr = device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
                                     IID_PPV_ARGS(&rootSignature));
    serialized->Release();
    if (FAILED(hr) || rootSignature == nullptr)
    {
        device->Release();
        return creation;
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
    pipeline.CS.pShaderBytecode = container.data();
    pipeline.CS.BytecodeLength = container.size();
    pipeline.pRootSignature = rootSignature;

    ID3D12PipelineState* state = nullptr;
    creation.result = device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&state));
    if (state != nullptr)
        state->Release();
    rootSignature->Release();
    device->Release();
    return creation;
}
#endif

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

    // The triple is the one dxil.dll recognises. It rejects the
    // dxil-pc-shadermodel6.x form with "Unknown target triple", and dxc emits
    // this one too.
    REQUIRE(text.find("target triple = \"dxil-ms-dx\"") != std::string::npos);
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
    // and the part table.
    REQUIRE(bytes.size() > 36);
    REQUIRE(ReadFourCC(bytes, 0) == "DXBC");
    REQUIRE(ReadU16(bytes, 20) == 1);
    REQUIRE(ReadU16(bytes, 22) == 0);
    REQUIRE(ReadU32(bytes, 24) == bytes.size());

    // The parts dxc writes ahead of the program, in its order, then the program.
    REQUIRE(ReadU32(bytes, 28) == 5);
    REQUIRE(ReadFourCC(bytes, ReadU32(bytes, 32)) == "SFI0");
    REQUIRE(ReadFourCC(bytes, ReadU32(bytes, 36)) == "ISG1");
    REQUIRE(ReadFourCC(bytes, ReadU32(bytes, 40)) == "OSG1");
    REQUIRE(ReadFourCC(bytes, ReadU32(bytes, 44)) == "PSV0");
    REQUIRE(ReadFourCC(bytes, ReadU32(bytes, 48)) == "DXIL");

    // The parts are laid out back to back, and the last one ends the container.
    const std::size_t dxil = FindPart(bytes, "DXIL");
    REQUIRE(dxil != 0);
    REQUIRE(dxil + 8 + ReadU32(bytes, dxil + 4) == bytes.size());
    const std::size_t part = dxil;
    const std::uint32_t partSize = ReadU32(bytes, part + 4);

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

    // The validation record, byte for byte what dxc emits for a compute shader
    // with the same stage, thread group size and entry name. The loop fixture's
    // kernel declares 32 x 2 x 1, and its entry is "main".
    // The record dxil.dll approves for validator version 1.9 with no resources:
    // the runtime info's size, the info itself (36 bytes), then the resource count,
    // the string table size and the semantic index count. SimplePSV requires the
    // parse to consume the part exactly (DxilContainerValidation.cpp:973), which is
    // why the three trailing words are part of the shape.
    const std::string expected(
        "\x24\x00\x00\x00"                     // RuntimeInfoSize = 36
        "\x00\x00\x00\x00\x00\x00\x00\x00" // the stage union, empty for compute
        "\x00\x00\x00\x00\x00\x00\x00\x00" // still the union
        "\x00\x00\x00\x00\xff\xff\xff\xff" // minimum and maximum wave lanes
        "\x05\x00\x00\x00"                     // compute, no view id
        "\x00\x00\x00\x00\x00\x00\x00\x00" // signature counts and output vectors
        "\x00\x00\x00\x00"                     // resource count
        "\x00\x00\x00\x00"                     // string table size
        "\x00\x00\x00\x00",                    // semantic index entries
        52);
    REQUIRE(PartBody(bytes, FindPart(bytes, "PSV0")) == expected);

    // The signature parts are the empty signature dxc writes for compute.
    REQUIRE(PartBody(bytes, FindPart(bytes, "SFI0")) == std::string(8, '\0'));
    REQUIRE(PartBody(bytes, FindPart(bytes, "ISG1")) == std::string("\x00\x00\x00\x00\x08\x00\x00\x00", 8));
    REQUIRE(PartBody(bytes, FindPart(bytes, "OSG1")) == std::string("\x00\x00\x00\x00\x08\x00\x00\x00", 8));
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
    // The entry point is not in this revision of the validation record, so the
    // reader reports none rather than inventing one.
    REQUIRE(shader->entryPoint.empty());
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
    const std::size_t part = FindPart(*later, "DXIL");
    REQUIRE(part != 0);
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
    REQUIRE(shader->entryPoint == "main");
    REQUIRE(shader->rawBytecode.size() == 2028u);
    REQUIRE(shader->rawBytecode[0] == 'B');
    REQUIRE(shader->rawBytecode[1] == 'C');
    REQUIRE(shader->rawBytecode[2] == 0xC0);
    REQUIRE(shader->rawBytecode[3] == 0xDE);
#endif
}

TEST_CASE("signing runs the container through the validator the runtime uses", "[dxil]")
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

    const auto signedBlob = SR::Backend::DXIL::SignContainer(*blob);
    if (!signedBlob)
    {
        // dxil.dll is not beside the test binary. D3D12 needs it to sign, so the
        // step is exercised where the library is present and skipped where it is
        // not, rather than pretending the container is loadable.
        INFO(SR::ToString(signedBlob.error()));
        REQUIRE(signedBlob.error().code == "SR-DXIL-030");
        SUCCEED("dxil.dll is not available to sign with");
        return;
    }

    // The validator approved the module: the container it returns carries the
    // digest the runtime checks, and the digest is not the one we wrote.
    REQUIRE(signedBlob->size() == blob->size());
    REQUIRE(ReadFourCC(*signedBlob, 0) == "DXBC");
    REQUIRE(std::memcmp(signedBlob->data() + 4, blob->data() + 4, 16) != 0);

    bool nonZero = false;
    for (unsigned index = 0; index < 16; ++index)
        nonZero = nonZero || (*signedBlob)[4 + index] != 0;
    REQUIRE(nonZero);

    // Everything but the digest is untouched.
    REQUIRE(std::memcmp(signedBlob->data() + 20, blob->data() + 20, blob->size() - 20) == 0);
}

TEST_CASE("a PC container survives a retarget", "[dxil]")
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

    const auto again = SR::Backend::DXIL::RetargetContainer(*blob, options);
    if (!again)
    {
        INFO(SR::ToString(again.error()));
        // Without dxil.dll nothing can be signed, and D3D12 would refuse the result
        // either way.
        REQUIRE(again.error().code == "SR-DXIL-030");
        SUCCEED("dxil.dll is not available to retarget with");
        return;
    }

    // The module already declared dxil-ms-dx, so the retarget is a copy: same parts,
    // same program, a fresh digest.
    const auto container = SR::Frontend::DxbcContainer::Parse(*again);
    REQUIRE(container.has_value());
    REQUIRE(container->Find("DXIL") != nullptr);
    REQUIRE(again->size() == blob->size());

    const std::size_t part = FindPart(*again, "DXIL");
    REQUIRE(part != 0);
    REQUIRE(ReadU32(*again, part + 8) == 0x00050060u);
}

TEST_CASE("a console global store is refused with its own code", "[dxil]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // The retail console compute shader stores through a raw GPU virtual address it
    // reads out of the resource, so no dx.op store can address the write. The
    // refusal is the retarget's own, not the validator's, and it fires before
    // signing: no dxil.dll is needed to branch on it.
    const auto bytes = ReadFile(std::filesystem::path(SR_CORPUS_ROOT) / "compiled" / "dxil" / "xbox" /
                                "compute_partitioned_header.dxil");
    if (bytes.empty())
    {
        SUCCEED("the console fixture is not present");
        return;
    }

    const SR::Backend::DXIL::ContainerOptions options;
    const auto retargeted = SR::Backend::DXIL::RetargetContainer(bytes, options);
    REQUIRE_FALSE(retargeted.has_value());

    INFO(SR::ToString(retargeted.error()));
    REQUIRE(retargeted.error().code == "SR-DXIL-032");
    // The call is named, and so is what the address is.
    REQUIRE(retargeted.error().message.find("xbox.global_store_dwordx4_with_cache") != std::string::npos);
    REQUIRE(retargeted.error().message.find("raw GPU virtual address") != std::string::npos);
#endif
}

TEST_CASE("a retargeted console container creates a D3D12 compute pipeline", "[dxil][d3d12]")
{
#if !defined(_WIN32) || !defined(SR_CORPUS_ROOT)
    SUCCEED("D3D12 creation is verified on Windows with the corpus");
#else
    // The console build of a shader with no memory access: nothing in it needs the
    // VA table, so the retarget produces a module the validator signs. The fixture
    // is built with the GDK's xdxc and kept beside its source.
    const auto bytes = ReadFile(std::filesystem::path(SR_CORPUS_ROOT) / "compiled" / "dxil" /
                                "xbox" / "plain_console.dxil");
    if (bytes.empty())
    {
        SUCCEED("the console fixture is not present");
        return;
    }

    const SR::Backend::DXIL::ContainerOptions options;
    const auto retargeted = SR::Backend::DXIL::RetargetContainer(bytes, options);
    if (!retargeted)
    {
        INFO(SR::ToString(retargeted.error()));
        // Without dxil.dll the container cannot carry the digest the runtime checks,
        // so there is nothing to hand D3D12.
        REQUIRE(retargeted.error().code == "SR-DXIL-030");
        SUCCEED("dxil.dll is not available to retarget with");
        return;
    }

    // The digest is the validator's: the assembler writes zeros and the retarget
    // must not leave them there, which is exactly the bug this test pins.
    bool digestWritten = false;
    for (unsigned index = 0; index < 16; ++index)
        digestWritten = digestWritten || (*retargeted)[4 + index] != 0;
    REQUIRE(digestWritten);

    const PipelineCreation creation = CreateComputePipeline(*retargeted);
    if (!creation.deviceAvailable)
    {
        SUCCEED("no D3D12 device is available");
        return;
    }

    INFO("CreateComputePipelineState returned 0x" << std::hex << creation.result);
    REQUIRE(creation.result == S_OK);

    // One flipped byte inside PSV0 invalidates the digest. The runtime must refuse
    // it: a test that passes on a container the runtime never parsed says nothing.
    std::vector<std::uint8_t> corrupted = *retargeted;
    const std::size_t psv = FindPart(corrupted, "PSV0");
    REQUIRE(psv != 0);
    corrupted[psv + 8] ^= 0xFF;
    const PipelineCreation refused = CreateComputePipeline(corrupted);
    REQUIRE(refused.deviceAvailable);
    REQUIRE(FAILED(refused.result));
#endif
}

TEST_CASE("the title shader's console memory calls are refused by name", "[dxil]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // shader0 is a real console shader whose memory operands are raw GPU virtual
    // addresses. Its calls are named xbox.*, which the PC validator does not know
    // and no dx.op can address, so the retarget refuses with the binding contract
    // instead of emitting a container the runtime calls corrupt.
    const auto bytes = ReadFile(std::filesystem::path(SR_CORPUS_ROOT) / "compiled" / "dxil" /
                                "xbox" / "title_shader0.dxil");
    if (bytes.empty())
    {
        SUCCEED("the title shader fixture is not present");
        return;
    }

    const SR::Backend::DXIL::ContainerOptions options;
    const auto retargeted = SR::Backend::DXIL::RetargetContainer(bytes, options);
    REQUIRE_FALSE(retargeted.has_value());

    INFO(SR::ToString(retargeted.error()));
    REQUIRE(retargeted.error().code == "SR-DXIL-032");
    REQUIRE(retargeted.error().message.find("xbox.global_") != std::string::npos);
    REQUIRE(retargeted.error().message.find("raw GPU virtual address") != std::string::npos);
#endif
}

TEST_CASE("the title shader retargets through its VA binding", "[dxil][d3d12]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // shader0 reaches memory through raw GPU virtual addresses. With the layer's
    // binding the pass looks each address up in the range table and stores through
    // the UAV it names, moving the module to shader model 6.6 for
    // createHandleFromBinding. The result is signed and the runtime builds it.
    const auto bytes = ReadFile(std::filesystem::path(SR_CORPUS_ROOT) / "compiled" / "dxil" /
                                "xbox" / "title_shader0.dxil");
    if (bytes.empty())
    {
        SUCCEED("the title shader fixture is not present");
        return;
    }

    SR::Backend::DXIL::ContainerOptions options;
    options.vaBinding.tableCapacity = 4096;
    options.vaBinding.uavCapacity = 4096;
    const auto retargeted = SR::Backend::DXIL::RetargetContainer(bytes, options);
    if (!retargeted)
    {
        INFO(SR::ToString(retargeted.error()));
        REQUIRE(retargeted.error().code == "SR-DXIL-030");
        SUCCEED("dxil.dll is not available to retarget with");
        return;
    }

    // The container states the shader model the module now needs.
    const std::size_t part = FindPart(*retargeted, "DXIL");
    REQUIRE(part != 0);
    REQUIRE(ReadU32(*retargeted, part + 8) == 0x00050066u);

    const PipelineCreation creation = CreateComputePipeline(*retargeted, true);
    if (!creation.deviceAvailable)
    {
        SUCCEED("no D3D12 device is available");
        return;
    }
    INFO("CreateComputePipelineState returned 0x" << std::hex << creation.result);
    REQUIRE(creation.result == S_OK);
#endif
}

TEST_CASE("the console store shader retargets through its VA binding", "[dxil][d3d12]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // The store shader writes through raw GPU virtual addresses and builds its
    // values with insertvalue; the pass flattens the chain and stores the dwords
    // through the UAV the table names.
    const auto bytes = ReadFile(std::filesystem::path(SR_CORPUS_ROOT) / "compiled" / "dxil" /
                                "xbox" / "compute_partitioned_header.dxil");
    if (bytes.empty())
    {
        SUCCEED("the console store fixture is not present");
        return;
    }

    SR::Backend::DXIL::ContainerOptions options;
    options.vaBinding.tableCapacity = 4096;
    options.vaBinding.uavCapacity = 4096;
    const auto retargeted = SR::Backend::DXIL::RetargetContainer(bytes, options);
    if (!retargeted)
    {
        INFO(SR::ToString(retargeted.error()));
        REQUIRE(retargeted.error().code == "SR-DXIL-030");
        SUCCEED("dxil.dll is not available to retarget with");
        return;
    }

    const std::size_t part = FindPart(*retargeted, "DXIL");
    REQUIRE(part != 0);
    REQUIRE(ReadU32(*retargeted, part + 8) == 0x00050066u);

    const PipelineCreation creation = CreateComputePipeline(*retargeted, true);
    if (!creation.deviceAvailable)
    {
        SUCCEED("no D3D12 device is available");
        return;
    }
    INFO("CreateComputePipelineState returned 0x" << std::hex << creation.result);
    REQUIRE(creation.result == S_OK);
#endif
}

TEST_CASE("the parser reads back the module the writer emitted", "[dxil]")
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

    // The bitcode the container carries, read through the frontend reader.
    const auto shader = SR::Frontend::DxilReader{}.Read(*blob);
    REQUIRE(shader.has_value());

    const auto parsed = SR::Backend::DXIL::ParseModule(shader->rawBytecode);
    std::string error;
    if (!parsed)
        error = SR::ToString(parsed.error());
    INFO(error);
    REQUIRE(parsed.has_value());

    // Exactly what the writer put there: the triple it declares, the metadata it
    // states, one declaration and one body.
    REQUIRE(parsed->triple == "dxil-ms-dx");
    REQUIRE(parsed->shaderModel == "cs 6.0");
    REQUIRE(parsed->entryPoint == "main");
    REQUIRE(parsed->functions.size() == 2);

    const auto* main = FindDefined(*parsed, "main");
    REQUIRE(main != nullptr);
    REQUIRE(main->blocks == 4);

    // The body the lowering emitted: seven register slots, then the thread ids.
    REQUIRE(main->instructions.size() == 34);
    REQUIRE(SR::Backend::DXIL::InstructionName(main->instructions[0].code) == "alloca");
    REQUIRE(SR::Backend::DXIL::InstructionName(main->instructions.back().code) == "ret");

    const std::string text = SR::Backend::DXIL::DumpModule(*parsed);
    REQUIRE(text.find("define main  4 blocks, 34 instructions") != std::string::npos);
    REQUIRE(text.find("declare dx.op.threadId.i32") != std::string::npos);
}

TEST_CASE("the parser names the constructs that keep the console module out of DXIL", "[dxil]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(std::filesystem::path(SR_CORPUS_ROOT) / "compiled" / "dxil" / "xbox" /
                                "compute_partitioned_header.dxil");
    if (bytes.empty())
    {
        SUCCEED("the console fixture is not present");
        return;
    }

    const auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());

    const auto parsed = SR::Backend::DXIL::ParseModule(shader->rawBytecode);
    REQUIRE(parsed.has_value());

    // The console module states itself: xs, 6.5, entry main, seven functions of
    // which one has a body.
    REQUIRE(parsed->triple == "dxil-ms-xb2");
    REQUIRE(parsed->shaderModel == "cs 6.5");
    REQUIRE(parsed->entryPoint == "main");
    REQUIRE(parsed->functions.size() == 7);

    const auto* main = FindDefined(*parsed, "main");
    REQUIRE(main != nullptr);
    REQUIRE(main->blocks == 6);

    // The two constructs the validator refuses are in the code, not in the
    // container: aggregate values built with insertvalue, and console-only calls.
    std::size_t insertValues = 0;
    std::size_t calls = 0;
    for (const auto& instruction : main->instructions)
    {
        const auto name = SR::Backend::DXIL::InstructionName(instruction.code);
        insertValues += name == "insertvalue" ? 1 : 0;
        calls += name == "call" ? 1 : 0;
    }
    REQUIRE(insertValues == 13);
    REQUIRE(calls == 17);
#endif
}
