#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "SR/Backend/Reemitter.hpp"
#include "SR/Common/Assertions.hpp"
#include "SR/Common/IL/Dump.hpp"
#include "SR/Backend/DXIL/Lower.hpp"
#include "SR/Backend/DXIL/Parse.hpp"
#include "SR/Common/IL/Interpreter.hpp"
#include "SR/Common/IL/Module.hpp"
#include "SR/Common/IL/Passes.hpp"
#include "SR/Common/IL/Verifier.hpp"
#include "SR/Frontend/Arch/Gfx/GfxLifter.hpp"
#include "SR/Frontend/Frontend.hpp"
#include "SR/Frontend/MasterReader.hpp"

namespace {

void PrintUsage()
{
    std::cout << "shader-recomp " << SR::Frontend::LibraryVersion() << '\n'
              << "Usage: shader-recomp [--version] [--help] <input>\n"
              << "       shader-recomp --inspect <input>\n"
              << "       shader-recomp [--arch <name>] [--stage <name>] [--dump-il] --spirv <output.spv> <input>\n"
              << "       shader-recomp [--arch <name>] [--stage <name>] --dxil <output.ll> <input>\n"
              << "       shader-recomp [--arch <name>] [--stage <name>] --dxbc <output.dxil> <input>\n"
              << '\n'
              << "Registered readers: spirv, xbox, dxil, dxbc, cubin, hsaco\n"
              << "Architectures: gfx10, gfx1013, gfx1030, gfx1100, gfx1150, gfx1200\n"
              << "An Xbox Series X|S container defaults to gfx1030.\n"
              << "Stages: compute (default for code objects), vertex, fragment, geometry.\n"
              << "Options: --test-abi, --wave64, --user-data <d0,d1,...>, --user-data-push <count>, --interpret,\n"
              << "         --dxil <output.ll> (LLVM IR text with DXIL metadata),\n"
              << "         --dxbc <output.dxil> (DXBC container for D3D12_SHADER_BYTECODE),\n"
              << "         --shader-model <60..68> (the shader model --dxbc declares),\n"
              << "         --sign (run --dxbc through dxil.dll, which D3D12 requires),\n"
              << "         --retarget <output.dxil> (rewrite an existing container for PC and sign it),\n"
              << "         --va-binding <table-root> <uav-root> <capacity> (the layer's VA tables),\n"
              << "         --dump-dxil <output.txt> (the module a container carries, as records),\n"
              << "         --gs-input <points|lines|lines-adj|triangles|triangles-adj>,\n"
              << "         --gs-output <points|line-strip|triangle-strip>, --gs-vertices <n>,\n"
              << "         --gs-output-registers <n>, --image-format <r32ui>,\n"
              << "         --buffer-format <number << 4 | data>,\n"
              << "         --buffer-abi <device|ssbo>, --mesh.\n";
}

std::vector<std::uint8_t> ReadFile(const std::string& path, bool& ok)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        ok = false;
        return {};
    }

    ok = true;
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void PrintShader(const SR::Frontend::DecodedShader& shader)
{
    std::size_t instructionCount = 0;
    for (const auto& function : shader.functions)
        instructionCount += function.instructions.size();

    std::cout << "format:        " << SR::Frontend::ToString(shader.format) << '\n'
              << "architecture:  " << shader.architecture << '\n'
              << "stage:         " << SR::IL::ToString(shader.stage) << '\n'
              << "entry:         " << (shader.entryPoint.empty() ? "<none>" : shader.entryPoint) << '\n'
              << "program ver:   0x" << std::hex << shader.programVersion << std::dec << '\n'
              << "functions:     " << shader.functions.size() << '\n'
              << "instructions:  " << instructionCount << '\n'
              << "raw bytecode:  " << shader.rawBytecode.size() << " bytes\n";

    for (const std::string& note : shader.notes)
        std::cout << "note:          " << note << '\n';
}

} // namespace

int main(int argc, char** argv)
{
    SR::InstallAssertionHandler("shader-recomp");
    std::string input;
    std::string output;
    std::string archName = "gfx1200";
    bool archSpecified = false;
    std::string stageName;
    std::string dxilOutput;
    std::string dxbcOutput;
    std::string retargetOutput;
    bool vaBindingGiven = false;
    std::uint32_t vaTableRoot = 0;
    std::uint32_t vaUavRoot = 0;
    std::uint32_t vaCapacity = 0;
    std::string rewriteOutput;
    bool dumpBlocks = false;
    std::string appendOutput;
    std::string typeOutput;
    std::string probeOutput;
    std::string dumpDxilOutput;
    std::uint32_t dxilShaderModel = 60;
    bool signContainer = false;
    bool inspect = false;
    bool recompile = false;
    bool dumpIl = false;
    bool testAbi = false;
    bool wave64 = false;
    bool interpret = false;
    std::vector<std::uint32_t> userData;
    bool userDataFromPush = false;
    SR::IL::InputTopology geometryInput = SR::IL::InputTopology::Triangles;
    SR::IL::OutputTopology geometryOutput = SR::IL::OutputTopology::TriangleStrip;
    std::uint32_t geometryVertices = 3;
    std::uint32_t geometryRegisters = 0;
    std::uint8_t imageFormat = 0;
    std::uint32_t bufferFormat = 0;
    SR::Frontend::Gfx::LiftOptions::BufferAbi bufferAbi =
        SR::Frontend::Gfx::LiftOptions::BufferAbi::Device;
    bool mesh = false;

    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument = argv[i];
        if (argument == "--version")
        {
            std::cout << "shader-recomp " << SR::Frontend::LibraryVersion() << '\n';
            return 0;
        }

        if (argument == "--help" || argument == "-h")
        {
            PrintUsage();
            return 0;
        }

        if (argument == "--inspect")
        {
            inspect = true;
            continue;
        }

        if (argument == "--dump-il")
        {
            dumpIl = true;
            continue;
        }

        if (argument == "--test-abi")
        {
            testAbi = true;
            continue;
        }

        if (argument == "--wave64")
        {
            wave64 = true;
            continue;
        }

        if (argument == "--interpret")
        {
            interpret = true;
            continue;
        }

        if (argument == "--arch" && i + 1 < argc)
        {
            archName = argv[++i];
            archSpecified = true;
            continue;
        }

        if (argument == "--stage" && i + 1 < argc)
        {
            stageName = argv[++i];
            continue;
        }

        if (argument == "--image-format" && i + 1 < argc)
        {
            const std::string_view name = argv[++i];
            if (name == "r32ui")
                imageFormat = 33; // SPIR-V ImageFormat R32ui
            else if (name == "r32f")
                imageFormat = 3; // SPIR-V ImageFormat R32f
            else
            {
                std::cerr << "unknown image format '" << name << "'\n";
                return 1;
            }
            continue;
        }

        if (argument == "--gs-input" && i + 1 < argc)
        {
            const std::string_view name = argv[++i];
            if (name == "points")
                geometryInput = SR::IL::InputTopology::Points;
            else if (name == "lines")
                geometryInput = SR::IL::InputTopology::Lines;
            else if (name == "lines-adj")
                geometryInput = SR::IL::InputTopology::LinesAdjacency;
            else if (name == "triangles")
                geometryInput = SR::IL::InputTopology::Triangles;
            else if (name == "triangles-adj")
                geometryInput = SR::IL::InputTopology::TrianglesAdjacency;
            else
            {
                std::cerr << "unknown geometry input topology '" << name << "'\n";
                return 1;
            }
            continue;
        }

        if (argument == "--gs-output" && i + 1 < argc)
        {
            const std::string_view name = argv[++i];
            if (name == "points")
                geometryOutput = SR::IL::OutputTopology::Points;
            else if (name == "line-strip")
                geometryOutput = SR::IL::OutputTopology::LineStrip;
            else if (name == "triangle-strip")
                geometryOutput = SR::IL::OutputTopology::TriangleStrip;
            else
            {
                std::cerr << "unknown geometry output topology '" << name << "'\n";
                return 1;
            }
            continue;
        }

        if (argument == "--gs-vertices" && i + 1 < argc)
        {
            geometryVertices = static_cast<std::uint32_t>(std::stoul(argv[++i]));
            continue;
        }

        if (argument == "--buffer-abi" && i + 1 < argc)
        {
            const std::string value = argv[++i];
            if (value == "ssbo")
                bufferAbi = SR::Frontend::Gfx::LiftOptions::BufferAbi::Ssbo;
            else if (value == "device")
                bufferAbi = SR::Frontend::Gfx::LiftOptions::BufferAbi::Device;
            else
            {
                std::cerr << "unknown buffer ABI: " << value << "\n";
                return 1;
            }
            continue;
        }

        if (argument == "--buffer-format" && i + 1 < argc)
        {
            bufferFormat = static_cast<std::uint32_t>(std::stoul(argv[++i]));
            continue;
        }

        if (argument == "--mesh")
        {
            mesh = true;
            continue;
        }

        if (argument == "--gs-output-registers" && i + 1 < argc)
        {
            geometryRegisters = static_cast<std::uint32_t>(std::stoul(argv[++i]));
            continue;
        }

        if (argument == "--user-data" && i + 1 < argc)
        {
            // The values state the block from its first word. Appending would put
            // them after the zeros `--user-data-push` reserved, so the two could
            // not be combined - and a gate needs both: the block is pushed, and
            // the values are known here for the interpreter and for folding.
            std::vector<std::uint32_t> stated;
            std::string_view text = argv[++i];
            while (!text.empty())
            {
                const std::size_t comma = text.find(',');
                const std::string_view field = text.substr(0, comma);
                stated.push_back(static_cast<std::uint32_t>(std::stoul(std::string(field), nullptr, 0)));
                text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
            }
            userData = std::move(stated);
            continue;
        }

        if (argument == "--user-data-push" && i + 1 < argc)
        {
            const auto count = static_cast<std::size_t>(std::stoul(argv[++i]));
            // The block is pushed at run time and holds `count` dwords. Values
            // already stated stay: the two options describe different things and
            // an order-dependent result would be a trap.
            if (userData.size() < count)
                userData.resize(count, 0u);
            userDataFromPush = true;
            continue;
        }

        if (argument == "--dxil" && i + 1 < argc)
        {
            dxilOutput = argv[++i];
            // The lift runs before the text can be lowered, so this takes the same
            // path as --spirv.
            recompile = true;
            continue;
        }

        if (argument == "--dump-dxil" && i + 1 < argc)
        {
            dumpDxilOutput = argv[++i];
            continue;
        }

        if (argument == "--retarget" && i + 1 < argc)
        {
            retargetOutput = argv[++i];
            continue;
        }

        if (argument == "--va-binding" && i + 3 < argc)
        {
            vaTableRoot = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
            vaUavRoot = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
            vaCapacity = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
            vaBindingGiven = true;
            continue;
        }

        if (argument == "--append-constant" && i + 1 < argc)
        {
            appendOutput = argv[++i];
            continue;
        }

        if (argument == "--append-type" && i + 1 < argc)
        {
            typeOutput = argv[++i];
            continue;
        }

        if (argument == "--blocks")
        {
            dumpBlocks = true;
            continue;
        }

        if (argument == "--rewrite" && i + 1 < argc)
        {
            rewriteOutput = argv[++i];
            continue;
        }

        if (argument == "--insert-probe" && i + 1 < argc)
        {
            probeOutput = argv[++i];
            continue;
        }

        if (argument == "--sign")
        {
            signContainer = true;
            continue;
        }

        if (argument == "--shader-model" && i + 1 < argc)
        {
            dxilShaderModel = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
            continue;
        }

        if (argument == "--dxbc" && i + 1 < argc)
        {
            dxbcOutput = argv[++i];
            recompile = true;
            continue;
        }

        if (argument == "--spirv" && i + 1 < argc)
        {
            output = argv[++i];
            recompile = true;
            continue;
        }

        if (argument.size() > 1 && argument[0] == '-')
        {
            std::cerr << "unknown option: " << argument << '\n';
            return 2;
        }

        if (input.empty())
        {
            input = argv[i];
            continue;
        }

        std::cerr << "unexpected argument: " << argument << '\n';
        return 2;
    }

    if (input.empty())
    {
        PrintUsage();
        return (inspect || recompile) ? 2 : 0;
    }

    bool ok = false;
    const auto bytes = ReadFile(input, ok);
    if (!ok)
    {
        std::cerr << "cannot open '" << input << "'\n";
        return 1;
    }

    if (!probeOutput.empty())
    {
        // The rewriter's insertion path: one duplicated instruction, every reference
        // after it shifted, then the validator decides whether the shift was right.
        const auto probed = SR::Backend::DXIL::InsertProbeContainer(bytes);
        if (!probed)
        {
            std::cerr << SR::ToString(probed.error()) << '\n';
            return 1;
        }

        std::ofstream out(probeOutput, std::ios::binary);
        out.write(reinterpret_cast<const char*>(probed->data()), static_cast<std::streamsize>(probed->size()));
        std::cout << "wrote " << probeOutput << ": " << probed->size()
                  << " bytes of container with one inserted instruction\n";
        return 0;
    }

    if (!typeOutput.empty())
    {
        const auto probed = SR::Backend::DXIL::AppendTypeProbe(bytes);
        if (!probed)
        {
            std::cerr << SR::ToString(probed.error()) << '\n';
            return 1;
        }
        std::ofstream out(typeOutput, std::ios::binary);
        out.write(reinterpret_cast<const char*>(probed->data()), static_cast<std::streamsize>(probed->size()));
        std::cout << "wrote " << typeOutput << ": " << probed->size()
                  << " bytes of container with one appended named struct\n";
        return 0;
    }

    if (!appendOutput.empty())
    {
        const auto probed = SR::Backend::DXIL::AppendConstantProbe(bytes);
        if (!probed)
        {
            std::cerr << SR::ToString(probed.error()) << '\n';
            return 1;
        }
        std::ofstream out(appendOutput, std::ios::binary);
        out.write(reinterpret_cast<const char*>(probed->data()), static_cast<std::streamsize>(probed->size()));
        std::cout << "wrote " << appendOutput << ": " << probed->size()
                  << " bytes of container with one appended constant\n";
        return 0;
    }

    if (dumpBlocks)
    {
        // The bitstream's own tree, which is what a rewrite has to reason about.
        const auto tree = SR::Backend::DXIL::DumpContainerBlocks(bytes);
        if (!tree)
        {
            std::cerr << SR::ToString(tree.error()) << '\n';
            return 1;
        }
        std::cout << *tree;
        return 0;
    }

    if (!rewriteOutput.empty())
    {
        // The rewriter's own proof: decode every record, encode it again, sign.
        const auto rewritten = SR::Backend::DXIL::RewriteContainer(bytes);
        if (!rewritten)
        {
            std::cerr << SR::ToString(rewritten.error()) << '\n';
            return 1;
        }

        std::ofstream out(rewriteOutput, std::ios::binary);
        out.write(reinterpret_cast<const char*>(rewritten->data()),
                  static_cast<std::streamsize>(rewritten->size()));
        std::cout << "wrote " << rewriteOutput << ": " << rewritten->size()
                  << " bytes of rewritten DXIL container\n";
        return 0;
    }

    if (!retargetOutput.empty())
    {
        // Nothing is lifted: the source module already holds the program, and only
        // its triple and container are replaced.
        SR::Backend::DXIL::ContainerOptions options;
        if (vaBindingGiven)
        {
            options.vaBinding.tableRootIndex = vaTableRoot;
            options.vaBinding.tableCapacity = vaCapacity;
            options.vaBinding.uavRangeRootIndex = vaUavRoot;
            options.vaBinding.uavCapacity = vaCapacity;
        }
        const auto retargeted = SR::Backend::DXIL::RetargetContainer(bytes, options);
        if (!retargeted)
        {
            std::cerr << SR::ToString(retargeted.error()) << '\n';
            return 1;
        }

        std::ofstream out(retargetOutput, std::ios::binary);
        out.write(reinterpret_cast<const char*>(retargeted->data()),
                  static_cast<std::streamsize>(retargeted->size()));
        std::cout << "wrote " << retargetOutput << ": " << retargeted->size()
                  << " bytes of retargeted DXIL container\n";
        return 0;
    }

    SR::Frontend::MasterReader reader;
    auto shader = reader.Read(bytes);
    if (!shader)
    {
        std::cerr << SR::ToString(shader.error()) << '\n';
        return 1;
    }

    if (!dumpDxilOutput.empty())
    {
        // The module the container carries, read as records rather than rebuilt.
        const auto parsed = SR::Backend::DXIL::ParseModule(shader->rawBytecode);
        if (!parsed)
        {
            std::cerr << SR::ToString(parsed.error()) << '\n';
            return 1;
        }

        std::ofstream out(dumpDxilOutput);
        out << SR::Backend::DXIL::DumpModule(*parsed);
        std::cout << "wrote " << dumpDxilOutput << ": " << parsed->functions.size() << " functions\n";
        return 0;
    }

    if (!stageName.empty())
    {
        if (stageName == "vertex")
            shader->stage = SR::IL::Stage::Vertex;
        else if (stageName == "fragment" || stageName == "pixel")
            shader->stage = SR::IL::Stage::Fragment;
        else if (stageName == "compute")
            shader->stage = SR::IL::Stage::Compute;
        else if (stageName == "geometry")
            shader->stage = SR::IL::Stage::Geometry;
        else if (stageName == "mesh")
            shader->stage = SR::IL::Stage::Mesh;
        else if (stageName == "task")
            shader->stage = SR::IL::Stage::Task;
        else
        {
            std::cerr << "unknown stage '" << stageName << "'\n";
            return 2;
        }
    }

    if (!recompile)
    {
        PrintShader(*shader);
        return 0;
    }

    if (shader->format != SR::Frontend::BinaryFormat::Hsaco
        && shader->format != SR::Frontend::BinaryFormat::XboxShader)
    {
        std::cerr << "recompilation currently targets AMDGPU code objects (hsaco) and Xbox Series X|S containers\n";
        return 1;
    }

    // Console programs are GFX10.3; the other formats keep the RDNA4 default.
    if (!archSpecified && shader->format == SR::Frontend::BinaryFormat::XboxShader)
        archName = "gfx1030";

    const auto* arch = SR::Frontend::Gfx::FindArch(archName);
    if (arch == nullptr)
    {
        std::cerr << "unknown architecture '" << archName << "'\n";
        return 2;
    }

    SR::Frontend::Gfx::LiftOptions liftOptions;
    liftOptions.testAbi = testAbi;
    liftOptions.wave64 = wave64;
    liftOptions.userData = userData;
    liftOptions.userDataFromPush = userDataFromPush;
    liftOptions.geometryInputTopology = geometryInput;
    liftOptions.geometryOutputTopology = geometryOutput;
    liftOptions.geometryOutputVertices = geometryVertices;
    liftOptions.geometryOutputRegisters = geometryRegisters;
    liftOptions.imageFormat = imageFormat;
    liftOptions.bufferFormat = bufferFormat;
    liftOptions.bufferAbi = bufferAbi;
    liftOptions.mesh = mesh;
    auto module = SR::Frontend::Gfx::Lift(*shader, arch->arch, "main", liftOptions);
    if (!module)
    {
        std::cerr << SR::ToString(module.error()) << '\n';
        return 1;
    }

    if (!dxbcOutput.empty())
    {
        SR::Backend::DXIL::ContainerOptions options;
        options.entry = (shader && !shader->entryPoint.empty()) ? shader->entryPoint : "main";
        options.shaderModel = dxilShaderModel;
    if (vaBindingGiven)
    {
        options.vaBinding.tableRootIndex = vaTableRoot;
        options.vaBinding.tableCapacity = vaCapacity;
        options.vaBinding.uavRangeRootIndex = vaUavRoot;
        options.vaBinding.uavCapacity = vaCapacity;
    }
        const auto blob = SR::Backend::DXIL::LowerToContainer(*module, options);
        if (!blob)
        {
            std::cerr << SR::ToString(blob.error()) << '\n';
            return 1;
        }
        std::vector<std::uint8_t> bytes = *blob;
        if (signContainer)
        {
            const auto signedBytes = SR::Backend::DXIL::SignContainer(bytes);
            if (!signedBytes)
            {
                std::cerr << SR::ToString(signedBytes.error()) << '\n';
                return 1;
            }
            bytes = *signedBytes;
        }

        std::ofstream out(dxbcOutput, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        std::cout << "wrote " << dxbcOutput << ": " << bytes.size() << " bytes of DXIL container"
                  << (signContainer ? " (signed)" : "") << '\n';
        return 0;
    }

    if (!dxilOutput.empty())
    {
        const auto text = SR::Backend::DXIL::LowerToText(*module);
        if (!text)
        {
            std::cerr << SR::ToString(text.error()) << '\n';
            return 1;
        }
        std::ofstream out(dxilOutput, std::ios::binary);
        out << *text;
        std::cout << "wrote " << dxilOutput << ": " << text->size() << " bytes of DXIL text\n";
        return 0;
    }

    std::vector<SR::Diagnostic> issues;
    const auto translated = SR::IL::VerifyModule(*module, &issues);
    if (!translated)
    {
        std::cerr << "translated IL: " << SR::ToString(translated.error()) << '\n';
        return 1;
    }

    if (const auto pipeline = SR::IL::RunPipeline(*module); !pipeline)
    {
        std::cerr << "pipeline (CFA -> SSA -> optimize): " << SR::ToString(pipeline.error()) << '\n';
        return 1;
    }

    const auto verified = SR::IL::VerifyModule(*module, &issues);
    if (!verified)
    {
        std::cerr << "SSA IL: " << SR::ToString(verified.error()) << '\n';
        return 1;
    }

    if (dumpIl)
        std::cout << SR::IL::DumpModule(*module);

    if (interpret)
    {
        // The model must see the same inputs the dispatch would: the user data
        // it was told about, not an empty block.
        SR::IL::ExecutionOptions executionOptions;
        executionOptions.userData = userData;
        const auto execution = SR::IL::Interpret(*module, executionOptions);
        if (!execution)
        {
            std::cerr << SR::ToString(execution.error()) << '\n';
            return 1;
        }

        std::cout << "buffer:";
        for (std::uint32_t index = 0; index < 64; ++index)
        {
            const auto entry = execution->buffer.find(index);
            if (entry != execution->buffer.end())
                std::cout << ' ' << index << '=' << entry->second;
        }
        std::cout << '\n';
    }

    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
    {
        std::cerr << SR::ToString(emission.error()) << '\n';
        return 1;
    }

    std::ofstream file(output, std::ios::binary);
    if (!file)
    {
        std::cerr << "cannot write '" << output << "'\n";
        return 1;
    }

    file.write(reinterpret_cast<const char*>(emission->words.data()),
               static_cast<std::streamsize>(emission->words.size() * sizeof(std::uint32_t)));
    if (!file)
    {
        std::cerr << "failed writing '" << output << "'\n";
        return 1;
    }

    std::cout << "wrote " << output << ": " << emission->words.size() << " SPIR-V words\n";
    return 0;
}
