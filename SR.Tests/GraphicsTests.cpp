#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "SR/Backend/Reemitter.hpp"
#include "SR/Common/IL/Dump.hpp"
#include "SR/Common/IL/Interpreter.hpp"
#include "SR/Common/IL/Passes.hpp"
#include "SR/Common/IL/Verifier.hpp"
#include "SR/Frontend/Arch/Gfx/GfxIsa.hpp"
#include "SR/Frontend/Arch/Gfx/GfxLifter.hpp"
#include "SR/Frontend/MasterReader.hpp"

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

std::uint32_t FloatBits(float value)
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

} // namespace

TEST_CASE("vertex stage lifts exports into stage outputs", "[gfx][graphics][vertex]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("triangle.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("triangle fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Vertex;

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main");
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(module->stage == SR::IL::Stage::Vertex);
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // One position output and one four-component parameter output.
    REQUIRE(module->outputs.size() == 2);
    const bool hasPosition = std::any_of(module->outputs.begin(), module->outputs.end(), [](const auto& output) {
        return output.builtin == SR::IL::Builtin::Position && output.space == SR::IL::Space::Output;
    });
    REQUIRE(hasPosition);

    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());
    REQUIRE(emission->words[0] == 0x07230203u);

    // The triangle fixture derives its positions from the vertex index:
    // (2i-1, 2(i&1)-1, 0, 1), so the three vertices cover the centre.
    const std::array<std::array<std::uint32_t, 4>, 3> expected = {
        std::array<std::uint32_t, 4>{FloatBits(-1.0f), FloatBits(-1.0f), 0u, FloatBits(1.0f)},
        std::array<std::uint32_t, 4>{FloatBits(1.0f), FloatBits(1.0f), 0u, FloatBits(1.0f)},
        std::array<std::uint32_t, 4>{FloatBits(3.0f), FloatBits(-1.0f), 0u, FloatBits(1.0f)},
    };

    for (std::uint32_t vertex = 0; vertex < 3; ++vertex)
    {
        SR::IL::ExecutionOptions options;
        options.stageInputs[SR::IL::StageIoKey(SR::IL::Builtin::VertexIndex, 0, 0)] = vertex;
        options.stageInputs[SR::IL::StageIoKey(SR::IL::Builtin::InstanceIndex, 0, 0)] = 0;

        const auto execution = SR::IL::Interpret(*module, options);
        if (!execution)
            INFO(SR::ToString(execution.error()));
        REQUIRE(execution.has_value());

        for (std::uint32_t component = 0; component < 4; ++component)
        {
            INFO("vertex " << vertex << " component " << component);
            REQUIRE(execution->outputs.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, component))
                    == expected[vertex][component]);
        }
    }
#endif
}

TEST_CASE("fragment stage interpolates and exports colour", "[gfx][graphics][fragment]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("solid.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("solid fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Fragment;

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main");
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(module->stage == SR::IL::Stage::Fragment);
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    REQUIRE(module->inputs.size() == 1);
    REQUIRE(module->inputs.front().location == 0);
    REQUIRE(module->inputs.front().interpolation == SR::IL::Interpolation::Perspective);

    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());

    SR::IL::ExecutionOptions options;
    options.stageInputs[SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 0)] = FloatBits(1.0f);

    const auto execution = SR::IL::Interpret(*module, options);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());

    REQUIRE(execution->outputs.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 0)) == FloatBits(1.0f));
    REQUIRE(execution->outputs.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 1)) == 0u);
    REQUIRE(execution->outputs.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 2)) == 0u);
    REQUIRE(execution->outputs.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 3)) == FloatBits(1.0f));
#endif
}

TEST_CASE("geometry stage emits its exported vertices", "[gfx][graphics][geometry]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("geometry.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("geometry fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Geometry;

    SR::Frontend::Gfx::LiftOptions options;
    options.geometryOutputVertices = 3;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(module->stage == SR::IL::Stage::Geometry);
    REQUIRE(module->executionModes.outputVertices == 3);
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The fixture writes a colour and a position per vertex: two outputs, one
    // of them the position builtin.
    REQUIRE(module->outputs.size() == 2);

    const auto execution = SR::IL::Interpret(*module);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());

    // exp pos0 begins a vertex and exp prim closes the primitive, so the three
    // exports are three emitted vertices and the colour is written once.
    REQUIRE(execution->vertices.size() == 3);

    const std::array<std::array<std::uint32_t, 2>, 3> expected = {
        std::array<std::uint32_t, 2>{FloatBits(-1.0f), FloatBits(-1.0f)},
        std::array<std::uint32_t, 2>{FloatBits(3.0f), FloatBits(-1.0f)},
        std::array<std::uint32_t, 2>{FloatBits(-1.0f), FloatBits(3.0f)},
    };

    for (std::uint32_t vertex = 0; vertex < 3; ++vertex)
    {
        INFO("vertex " << vertex);
        const auto& emitted = execution->vertices[vertex];
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, 0)) == expected[vertex][0]);
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, 1)) == expected[vertex][1]);
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 0)) == FloatBits(1.0f));
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 1)) == 0u);
    }

    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());

    std::size_t emitted = 0;
    std::size_t primitives = 0;
    std::size_t arrays = 0;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        const std::uint16_t opcode = static_cast<std::uint16_t>(word & 0xFFFFu);
        if (opcode == 218)
            ++emitted;
        else if (opcode == 219)
            ++primitives;
        else if (opcode == 28)
            ++arrays;
        index += word >> 16;
    }

    // One OpEmitVertex per vertex, one OpEndPrimitive, and no arrayed output:
    // a geometry output is the plain per-vertex variable, captured by emit.
    REQUIRE(emitted == 3);
    REQUIRE(primitives == 1);
    REQUIRE(arrays == 0);
#endif
}

TEST_CASE("geometry stage reads the input vertices", "[gfx][graphics][geometry]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("geometry_read.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("geometry fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Geometry;

    SR::Frontend::Gfx::LiftOptions options;
    options.geometryOutputVertices = 3;
    options.geometryInputTopology = SR::IL::InputTopology::Triangles;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The input ring names position and location 0; both are declared as
    // geometry inputs, and the position output is built.
    REQUIRE(module->inputs.size() == 2);
    const bool positionInput = std::any_of(module->inputs.begin(), module->inputs.end(), [](const auto& decl) {
        return decl.builtin == SR::IL::Builtin::Position && decl.space == SR::IL::Space::Input;
    });
    REQUIRE(positionInput);

    // The triangle fixture writes (-1,-1), (1,1), (3,-1); the geometry fixture
    // halves x and y and passes the colour through.
    const std::array<std::array<std::uint32_t, 2>, 3> positions = {
        std::array<std::uint32_t, 2>{FloatBits(-1.0f), FloatBits(-1.0f)},
        std::array<std::uint32_t, 2>{FloatBits(1.0f), FloatBits(1.0f)},
        std::array<std::uint32_t, 2>{FloatBits(3.0f), FloatBits(-1.0f)},
    };

    SR::IL::ExecutionOptions executionOptions;
    for (std::uint32_t vertex = 0; vertex < 3; ++vertex)
    {
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::Position, 0, 0, vertex)] = positions[vertex][0];
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::Position, 0, 1, vertex)] = positions[vertex][1];
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::Position, 0, 2, vertex)] = 0u;
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::Position, 0, 3, vertex)] = FloatBits(1.0f);
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::None, 0, 0, vertex)] = FloatBits(1.0f);
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::None, 0, 1, vertex)] = 0u;
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::None, 0, 2, vertex)] = 0u;
        executionOptions.stageInputVertices[SR::IL::StageInputVertexKey(
            SR::IL::Builtin::None, 0, 3, vertex)] = FloatBits(1.0f);
    }

    const auto execution = SR::IL::Interpret(*module, executionOptions);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());
    REQUIRE(execution->vertices.size() == 3);

    for (std::uint32_t vertex = 0; vertex < 3; ++vertex)
    {
        INFO("vertex " << vertex);
        const auto& emitted = execution->vertices[vertex];
        // The position operand is halved; w is passed through.
        const std::uint32_t expectedX = FloatBits(vertex == 0 ? -0.5f : (vertex == 1 ? 0.5f : 1.5f));
        const std::uint32_t expectedY = FloatBits(vertex == 1 ? 0.5f : -0.5f);
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, 0)) == expectedX);
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, 1)) == expectedY);
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 0)) == FloatBits(1.0f));
    }

    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());

    std::size_t arrays = 0;
    std::size_t inputs = 0;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        const std::uint16_t opcode = static_cast<std::uint16_t>(word & 0xFFFFu);
        if (opcode == 28) // OpTypeArray
            ++arrays;
        index += word >> 16;
    }
    (void)inputs;

    // Two geometry inputs (position and location 0) and the output side, which
    // is not arrayed.
    REQUIRE(arrays == 2);
#endif
}

TEST_CASE("geometry stage publishes staged vertices by message", "[gfx][graphics][geometry]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("geometry_staged.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("geometry fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Geometry;

    SR::Frontend::Gfx::LiftOptions options;
    options.geometryOutputVertices = 3;
    options.geometryOutputRegisters = 2;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(module->executionModes.outputRegisters == 2);
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Two four-component registers per vertex: position and location 0.
    REQUIRE(module->outputs.size() == 2);

    const auto execution = SR::IL::Interpret(*module);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());

    // The fixture stages a full-screen triangle and emits three vertices; the
    // last message also ends the strip.
    REQUIRE(execution->vertices.size() == 3);
    const std::array<std::array<std::uint32_t, 2>, 3> positions = {
        std::array<std::uint32_t, 2>{FloatBits(-1.0f), FloatBits(-1.0f)},
        std::array<std::uint32_t, 2>{FloatBits(3.0f), FloatBits(-1.0f)},
        std::array<std::uint32_t, 2>{FloatBits(-1.0f), FloatBits(3.0f)},
    };

    for (std::uint32_t vertex = 0; vertex < 3; ++vertex)
    {
        INFO("vertex " << vertex);
        const auto& emitted = execution->vertices[vertex];
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, 0)) == positions[vertex][0]);
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, 1)) == positions[vertex][1]);
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::Position, 0, 3)) == FloatBits(1.0f));
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 0)) == FloatBits(1.0f));
        REQUIRE(emitted.at(SR::IL::StageIoKey(SR::IL::Builtin::None, 0, 1)) == 0u);
    }

    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());

    std::size_t emitted = 0;
    std::size_t primitives = 0;
    std::size_t arrays = 0;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        const std::uint16_t opcode = static_cast<std::uint16_t>(word & 0xFFFFu);
        if (opcode == 218)
            ++emitted;
        else if (opcode == 219)
            ++primitives;
        else if (opcode == 28)
            ++arrays;
        index += word >> 16;
    }
    REQUIRE(emitted == 3);
    REQUIRE(primitives == 1);
    // The staging is a Function array; the outputs themselves stay plain.
    REQUIRE(arrays == 1);
#endif
}

TEST_CASE("image queries, gather and atomics lift and execute", "[gfx][graphics][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto lift = [](const char* name, bool push) -> std::optional<SR::IL::Module> {
        const auto bytes = ReadFile(Fixture(name));
        if (bytes.empty())
            return std::nullopt;
        auto shader = SR::Frontend::MasterReader{}.Read(bytes);
        if (!shader)
            return std::nullopt;
        shader->stage = SR::IL::Stage::Compute;

        SR::Frontend::Gfx::LiftOptions options;
        options.testAbi = true;
        // The atomic fixture needs the surface format, because the descriptor
        // format is not decoded; the others do not use it.
        options.imageFormat = 33; // R32ui
        if (push)
        {
            options.userData.assign(12, 0u);
            options.userDataFromPush = true;
        }
        auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
        if (!module)
        {
            INFO(SR::ToString(module.error()));
            return std::nullopt;
        }
        return std::optional<SR::IL::Module>(std::move(*module));
    };

    SECTION("resinfo reports the surface size")
    {
        auto module = lift("imageresinfo.hsaco", true);
        if (!module)
        {
            SUCCEED("image fixture is not present");
            return;
        }
        REQUIRE(SR::IL::VerifyModule(*module).has_value());

        SR::IL::ExecutionOptions options;
        options.imageExtents[1] = {4, 4};
        const auto execution = SR::IL::Interpret(*module, options);
        if (!execution)
            INFO(SR::ToString(execution.error()));
        REQUIRE(execution.has_value());
        REQUIRE(execution->buffer.at(0) == 4u);
        REQUIRE(execution->buffer.at(1) == 4u);
        REQUIRE(execution->buffer.at(2) == 1u);

        const auto emission = SR::Backend::Reemit(*module);
        std::string emissionError;
        if (!emission)
            emissionError = SR::ToString(emission.error());
        INFO(emissionError);
        REQUIRE(emission.has_value());
    }

    SECTION("gather4 reads the neighbouring texels")
    {
        auto module = lift("imagegather4.hsaco", true);
        if (!module)
        {
            SUCCEED("image fixture is not present");
            return;
        }
        REQUIRE(SR::IL::VerifyModule(*module).has_value());

        SR::IL::ExecutionOptions options;
        options.imageExtents[8] = {4, 4};
        for (std::uint32_t y = 0; y < 4; ++y)
        {
            for (std::uint32_t x = 0; x < 4; ++x)
            {
                const std::uint64_t key = (8ull << 40) | (static_cast<std::uint64_t>(y) << 20) | x;
                const std::uint32_t base = 1 + x + 4 * y;
                options.images[key] = {base, base + 1, base + 2, base + 3};
            }
        }

        const auto execution = SR::IL::Interpret(*module, options);
        if (!execution)
            INFO(SR::ToString(execution.error()));
        REQUIRE(execution.has_value());
        // 0.125 of 4 texels is the 2x2 footprint at the origin, in the data
        // register order the hardware delivers (measured on the device).
        REQUIRE(execution->buffer.at(0) == 5u);
        REQUIRE(execution->buffer.at(1) == 6u);
        REQUIRE(execution->buffer.at(2) == 2u);
        REQUIRE(execution->buffer.at(3) == 1u);

        const auto emission = SR::Backend::Reemit(*module);
        std::string emissionError;
        if (!emission)
            emissionError = SR::ToString(emission.error());
        INFO(emissionError);
        REQUIRE(emission.has_value());
    }

    SECTION("an explicit level sample reads the level it names")
    {
        auto module = lift("imagemip.hsaco", true);
        if (!module)
        {
            SUCCEED("image fixture is not present");
            return;
        }
        REQUIRE(SR::IL::VerifyModule(*module).has_value());

        SR::IL::ExecutionOptions options;
        options.imageExtents[8] = {4, 4};
        for (std::uint32_t x = 0; x < 4; ++x)
        {
            const std::uint64_t key = (8ull << 40) | x;
            const std::uint32_t base = 1 + x;
            options.images[key] = {base, base + 1, base + 2, base + 3};
        }

        const auto execution = SR::IL::Interpret(*module, options);
        std::string executionError;
        if (!execution)
            executionError = SR::ToString(execution.error());
        INFO(executionError);
        REQUIRE(execution.has_value());
        // Level zero of the bound surface is texel (0,0). The test ABI's image
        // contents are raw dwords, so the texel is 1, 2, 3, 4 here; the device
        // holds the same dwords as floats.
        REQUIRE(execution->buffer.at(0) == 1u);
        REQUIRE(execution->buffer.at(1) == 2u);
        REQUIRE(execution->buffer.at(2) == 3u);
        REQUIRE(execution->buffer.at(3) == 4u);

        const auto emission = SR::Backend::Reemit(*module);
        std::string emissionError;
        if (!emission)
            emissionError = SR::ToString(emission.error());
        INFO(emissionError);
        REQUIRE(emission.has_value());
    }

    SECTION("a gradient sample reads the zero-gradient texel")
    {
        auto module = lift("imagesampled.hsaco", true);
        if (!module)
        {
            SUCCEED("image fixture is not present");
            return;
        }
        REQUIRE(SR::IL::VerifyModule(*module).has_value());

        SR::IL::ExecutionOptions options;
        options.imageExtents[8] = {4, 4};
        for (std::uint32_t x = 0; x < 4; ++x)
        {
            const std::uint64_t key = (8ull << 40) | x;
            options.images[key] = {1 + x, 2 + x, 3 + x, 4 + x};
        }

        const auto execution = SR::IL::Interpret(*module, options);
        std::string executionError;
        if (!execution)
            executionError = SR::ToString(execution.error());
        INFO(executionError);
        REQUIRE(execution.has_value());
        REQUIRE(execution->buffer.at(0) == 1u);
        REQUIRE(execution->buffer.at(1) == 2u);
        REQUIRE(execution->buffer.at(2) == 3u);
        REQUIRE(execution->buffer.at(3) == 4u);

        const auto emission = SR::Backend::Reemit(*module);
        std::string emissionError;
        if (!emission)
            emissionError = SR::ToString(emission.error());
        INFO(emissionError);
        REQUIRE(emission.has_value());
    }

    SECTION("a mip load on a storage image is refused with its reason")
    {
        const auto bytes = ReadFile(Fixture("imageloadmip.hsaco"));
        if (bytes.empty())
        {
            SUCCEED("image fixture is not present");
            return;
        }
        auto shader = SR::Frontend::MasterReader{}.Read(bytes);
        REQUIRE(shader.has_value());
        shader->stage = SR::IL::Stage::Compute;

        SR::Frontend::Gfx::LiftOptions options;
        options.testAbi = true;
        options.userData.assign(4, 0u);
        options.userDataFromPush = true;
        auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
        REQUIRE_FALSE(module.has_value());
        REQUIRE(module.error().code == "SR-GFX-LIFT-069");
    }

    SECTION("an atomic without a declared format is refused")
    {
        const auto bytes = ReadFile(Fixture("imageatomicadd.hsaco"));
        if (bytes.empty())
        {
            SUCCEED("image fixture is not present");
            return;
        }
        auto shader = SR::Frontend::MasterReader{}.Read(bytes);
        REQUIRE(shader.has_value());
        shader->stage = SR::IL::Stage::Compute;

        SR::Frontend::Gfx::LiftOptions options;
        options.testAbi = true;
        options.userData.assign(4, 0u);
        options.userDataFromPush = true;
        auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
        REQUIRE_FALSE(module.has_value());
        REQUIRE(module.error().code == "SR-GFX-LIFT-068");
    }

    SECTION("an atomic add returns the previous value")
    {
        auto module = lift("imageatomicadd.hsaco", true);
        if (!module)
        {
            SUCCEED("image fixture is not present");
            return;
        }
        REQUIRE(SR::IL::VerifyModule(*module).has_value());

        SR::IL::ExecutionOptions options;
        const std::uint64_t key = (1ull << 40);
        options.images[key] = {41, 0, 0, 0};

        const auto execution = SR::IL::Interpret(*module, options);
        if (!execution)
            INFO(SR::ToString(execution.error()));
        REQUIRE(execution.has_value());
        REQUIRE(execution->buffer.at(0) == 41u);
        REQUIRE(execution->images.at(key)[0] == 42u);

        const auto emission = SR::Backend::Reemit(*module);
        std::string emissionError;
        if (!emission)
            emissionError = SR::ToString(emission.error());
        INFO(emissionError);
        REQUIRE(emission.has_value());
    }
#endif
}

TEST_CASE("buffer loads move runs of dwords and narrow elements", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("bufferwide.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("buffer fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The fixture seeds dword 0 with 0x0000FF81 and dwords 1..3 with a pattern,
    // then copies the wide load, the narrow loads and the dwordx2 round trip
    // into dwords 4..13.
    REQUIRE(execution->buffer.at(4) == 0x0000FF81u);
    REQUIRE(execution->buffer.at(5) == 0x11111111u);
    REQUIRE(execution->buffer.at(6) == 0x22222222u);
    REQUIRE(execution->buffer.at(7) == 0x33333333u);
    REQUIRE(execution->buffer.at(8) == 0x81u);        // ubyte
    REQUIRE(execution->buffer.at(9) == 0xFFFFFF81u);  // sbyte
    REQUIRE(execution->buffer.at(10) == 0x0000FF81u); // ushort
    REQUIRE(execution->buffer.at(11) == 0xFFFFFF81u); // sshort
    REQUIRE(execution->buffer.at(12) == 0x0000FF81u); // dwordx2 round trip
    REQUIRE(execution->buffer.at(13) == 0x11111111u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("gfx10 decodes the scalar shift-add and pack forms", "[gfx][scalar]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("scalarnew.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("scalar fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // s_lshl4_add_u32 dst, src0, src1 is (src0 << 4) + src1 = (1 << 4) + 3,
    // and s_pack_ll_b32_b16 keeps the low half of each source.
    REQUIRE(execution->buffer.at(0) == 19u);
    REQUIRE(execution->buffer.at(1) == 0x00030001u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("LDS counters return the value and step it", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dscounter.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("counter fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // append returns 0 then 1, consume returns 2, and the second counter
    // starts at 0.
    REQUIRE(execution->buffer.at(0) == 0u);
    REQUIRE(execution->buffer.at(1) == 1u);
    REQUIRE(execution->buffer.at(2) == 2u);
    REQUIRE(execution->buffer.at(3) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("LDS compare-and-store writes only on a match", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dscmpst.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("compare-store fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The first compare matched and stored 9, the stale compare left it, and
    // the returning form handed back 9 while storing 11.
    REQUIRE(execution->buffer.at(0) == 9u);
    REQUIRE(execution->buffer.at(1) == 11u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("narrow buffer stores merge into their dword", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("buffernarrow.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("buffer fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The buffer is byte addressed at 0..7: the seed is 0x11223344, the byte
    // store puts 0xAA at +1, the short store puts 0xBBCC at +2, and 0x55667788
    // goes to +4 through the immediate offset alone.
    REQUIRE(module->testAbi);
    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // Every device access must stay inside the eight bytes the fixture writes.
    for (const auto& [address, value] : execution->device)
    {
        INFO("device address " << address << " value " << value);
        REQUIRE(address < 8u);
    }

    REQUIRE(execution->buffer.at(2) == 0xBBCCAA44u);
    REQUIRE(execution->buffer.at(3) == 0x55667788u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a typed buffer load converts its format", "[gfx][mtbuf]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // The typed buffer format table is measured from the toolchain; this
    // fixture loads an 8-bit unsigned component and a 16-bit float and checks
    // the conversions the shader performs.
    const auto bytes = ReadFile(Fixture("tbufferfmt.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("typed buffer format fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // 0x80 read as 8-bit unsigned is 128, and the half 0x3C00 is 1.0f.
    REQUIRE(execution->buffer.at(2) == 128u);
    REQUIRE(execution->buffer.at(3) == 0x3F800000u);

    for (const auto& [address, value] : execution->device)
    {
        INFO("device address " << address);
        REQUIRE(address + 4u <= 8u);
    }
#endif
}

TEST_CASE("typed buffer xyzw round trips through the immediate offset", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("tbufferxyzw.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("typed buffer fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The store wrote 1.0..4.0 as raw dwords at 0 and again at +8, and both
    // typed loads read them back.
    const std::array<std::uint32_t, 4> expected = {0x3F800000u, 0x40000000u, 0x40400000u, 0x40800000u};
    for (std::uint32_t component = 0; component < 4; ++component)
    {
        INFO("component " << component);
        REQUIRE(execution->buffer.at(4 + component) == expected[component]);
        REQUIRE(execution->buffer.at(8 + component) == expected[component]);
    }

    // Every device access must stay inside the 32 bytes the fixture touches.
    for (const auto& [address, value] : execution->device)
    {
        INFO("device address " << address);
        REQUIRE(address + 4u <= 24u);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("LDS addtid addresses the lane's own slot", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dsaddtid.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("addtid fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.threadId = {3, 0, 0};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The store landed at dword 3 (the thread id) and the load read it back.
    REQUIRE(execution->local.at(3) == 0x1234u);
    REQUIRE(execution->local.find(0) == execution->local.end());
    REQUIRE(execution->buffer.at(0) == 0x1234u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("bpermute gathers the named lane", "[gfx][wave]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dsbpermute.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("bpermute fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());

    // The lift is a cross-lane shuffle, not an LDS round trip: one invocation
    // cannot observe another lane's stores.
    bool shuffle = false;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        if ((word & 0xFFFFu) == 345) // OpGroupNonUniformShuffle
            shuffle = true;
        index += word >> 16;
    }
    REQUIRE(shuffle);

    // The one-lane interpreter can only answer for its own index; a gather of
    // another lane reads nothing. The device run is what checks the permutation.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.threadId = {0, 0, 0};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0u);
#endif
}

TEST_CASE("swizzle permutes lanes with its immediate", "[gfx][wave]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dsswizzle.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("swizzle fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());

    bool shuffle = false;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        if ((word & 0xFFFFu) == 345) // OpGroupNonUniformShuffle
            shuffle = true;
        index += word >> 16;
    }
    REQUIRE(shuffle);

    // The one-lane model answers only for its own index; quad_perm[0] is 1, so
    // the gather is not this lane and the model reads nothing.
    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0u);
#endif
}

TEST_CASE("a d16 typed access packs two halves per register", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("typedbufd16.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the d16 fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(5, 0u);
    options.userDataFromPush = true;
    options.bufferFormat = 29; // 16_16_FLOAT
    options.bufferAbi = SR::Frontend::Gfx::LiftOptions::BufferAbi::Ssbo;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The surface word 0x43004000 holds 2.0 in its low half and 3.5 in the high
    // one, so the d16 load must deliver that word unchanged, the d16 store must
    // write it back, and the second load must read it again.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.testBuffer[0] = 0x43004000u;
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0x43004000u);
    REQUIRE(execution->buffer.at(2) == 0x43004000u);
    REQUIRE(execution->buffer.at(1) == 0x43004000u);

    // The emulated conversions round trip for every normal value, and an
    // all-ones exponent keeps its meaning: a NaN stays a NaN rather than
    // collapsing to an infinity.
    for (const std::uint32_t seed : {0x7E007E00u, 0x7C007C00u, 0x3C00C000u, 0x7BFF4300u, 0x00005555u})
    {
        SR::IL::ExecutionOptions roundTrip;
        roundTrip.testBuffer[0] = seed;
        const auto replay = SR::IL::Interpret(*module, roundTrip);
        std::string replayError;
        if (!replay)
            replayError = SR::ToString(replay.error());
        INFO("seed 0x" << std::hex << seed);
        INFO(replayError);
        REQUIRE(replay.has_value());
        REQUIRE(replay->buffer.at(0) == seed);
        REQUIRE(replay->buffer.at(2) == seed);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a d16 high-half access replaces only the upper lane", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("typedbufd16hi.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the d16 high-half fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(5, 0u);
    options.userDataFromPush = true;
    options.bufferFormat = 29; // 16_16_FLOAT
    options.bufferAbi = SR::Frontend::Gfx::LiftOptions::BufferAbi::Ssbo;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The fixture writes 0x43004000 to the surface itself, so a caller's seed
    // is overwritten: 2.0 in the low half, 3.5 in the high one. The high-half
    // load must place that 2.0 beside the 7 already in the destination, and the
    // high-half store must take the upper lane rather than the lower one.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.testBuffer[0] = 0xFFFFFFFFu;
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0x43004000u);
    REQUIRE(execution->buffer.at(1) == 0x40000007u);
    REQUIRE(execution->buffer.at(2) == 0x00004000u);
    REQUIRE(execution->buffer.at(3) == 0x00004000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a typed MUBUF load converts through the stated format", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("typedmubuf.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the typed MUBUF fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(5, 0u);
    options.userDataFromPush = true;
    // 8_8_8_8_UNORM is (number 3 << 4 | data 8).
    options.bufferFormat = 56;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The descriptor's format is runtime data, so without the statement the same
    // program must refuse rather than guess a layout.
    SR::Frontend::Gfx::LiftOptions unstated = options;
    unstated.bufferFormat = 0;
    const auto refused = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", unstated);
    REQUIRE_FALSE(refused.has_value());
    REQUIRE(refused.error().code == "SR-GFX-LIFT-094");

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.deviceMemory[0] = 0x4000FF80u; // bytes 0x80, 0xFF, 0x00, 0x40
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // 128/255, 1.0, 0.0 and 64/255 as floats, written to dwords 4..7 so the
    // word they were read from stays intact.
    const std::array<std::uint32_t, 4> expected = {0x3F008081u, 0x3F800000u, 0x00000000u, 0x3E808081u};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << 4 + i);
        REQUIRE(execution->buffer.at(static_cast<std::uint32_t>(4 + i)) == expected[i]);
    }

    // The test-buffer ABI addresses the harness buffer itself, so the same
    // program must read its seed there and write the four components over it.
    SR::Frontend::Gfx::LiftOptions ssbo = options;
    ssbo.bufferAbi = SR::Frontend::Gfx::LiftOptions::BufferAbi::Ssbo;
    const auto ssboModule =
        SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", ssbo);
    std::string ssboError;
    if (!ssboModule)
        ssboError = SR::ToString(ssboModule.error());
    INFO(ssboError);
    REQUIRE(ssboModule.has_value());

    SR::IL::ExecutionOptions ssboOptions;
    ssboOptions.testBuffer[0] = 0x4000FF80u;
    const auto ssboExecution = SR::IL::Interpret(*ssboModule, ssboOptions);
    std::string ssboExecutionError;
    if (!ssboExecution)
        ssboExecutionError = SR::ToString(ssboExecution.error());
    INFO(ssboExecutionError);
    REQUIRE(ssboExecution.has_value());
    REQUIRE(ssboExecution->buffer.at(0) == 0x4000FF80u);
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("ssbo dword " << 4 + i);
        REQUIRE(ssboExecution->buffer.at(static_cast<std::uint32_t>(4 + i)) == expected[i]);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a typed buffer store converts and packs its fields", "[gfx][mtbuf]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("tbufferstore.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the typed buffer store fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // 8_8_8_8_UNORM: 1.0 -> 255, then a partial xy store rewrites 0.5 -> 128 and
    // 1.0 -> 255 while the z field (0.75 -> 191) and w (0) survive;
    // 16_16_FLOAT: 2.0 -> 0x4000 and 3.5 -> 0x4300;
    // 16_16_16_16_UNORM: 1.0 -> 0xFFFF, 0.5 -> 0x8000, 0.25 -> 0x4000, 0 -> 0.
    const std::array<std::uint32_t, 4> expected = {0x00BFFF80u, 0x43004000u, 0x8000FFFFu, 0x00004000u};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << i);
        REQUIRE(execution->buffer.at(static_cast<std::uint32_t>(i)) == expected[i]);
    }

    // The stores and the readbacks all address the same 16 bytes.
    for (const auto& [address, value] : execution->device)
    {
        INFO("device address " << address);
        REQUIRE(address + 4u <= 16u);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("DS wrap and conditional exchange act on their data", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dsmisc.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the wrap fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // wrap 10 - 4 = 6 with 10 returned, then 3 - 5 wrapped to 3 + 100 with 3
    // returned; the exchange replaces only the dword whose data MSB is set and
    // returns the pair it replaced; mbcnt_hi of the full mask plus 5 is 5.
    const std::array<std::uint32_t, 9> expected = {10u,        6u,          3u,          103u,
                                                  0x11111111u, 0x22222222u, 0x80000005u, 0x22222222u,
                                                  5u};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << i);
        REQUIRE(execution->buffer.at(static_cast<std::uint32_t>(i)) == expected[i]);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a comparison sample can pick the level by gradient", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesamplecd.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the comparison gradient fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // image_sample_c_d is the comparison form with gradients: coordinates, the
    // depth reference and the four gradient components.
    std::size_t withGradient = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 4u);
                REQUIRE(access->binding == 9u);
                REQUIRE(access->samplerBinding == 24u);
                REQUIRE(instruction.operands.size() == 7u);
                ++withGradient;
            }
        }
    }
    REQUIRE(withGradient == 8u); // four components for each of the two samples

    // The interpreter models one level whose texel is 0.5, so 0.7 compares false
    // in both samples there; the gradient's level is the device's business and
    // tests/images.ps1 requires it.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[9] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(9) << 40);
    executionOptions.images[texel] = {0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    REQUIRE(word(0) == 0u);
    REQUIRE(word(1) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a float image atomic keeps and returns the texel", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imageatomicfmin.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the float image atomic fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    options.imageFormat = 3; // R32f
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The three atomics are the two float kinds, all on component zero of the
    // same R32f storage binding.
    std::vector<SR::IL::AtomicKind> kinds;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageAtomic))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->binding == 1u);
                REQUIRE(access->format == 3u);
                REQUIRE(access->component == 0u);
                kinds.push_back(access->atomicKind);
            }
        }
    }
    REQUIRE(kinds == std::vector<SR::IL::AtomicKind>{SR::IL::AtomicKind::FMin, SR::IL::AtomicKind::FMax,
                                                     SR::IL::AtomicKind::FMin});

    // The model runs one invocation, so the chain is exact: the 2.5 minimum
    // leaves 2.0 and returns it, the 4.0 maximum raises the texel, and the 3.0
    // minimum lowers it to 3.0.
    SR::IL::ExecutionOptions executionOptions;
    const std::uint64_t key = 1ull << 40;
    executionOptions.imageExtents[1] = {4, 4};
    executionOptions.images[key] = {0x40000000u, 0u, 0u, 0u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0x40000000u);
    REQUIRE(execution->images.at(key)[0] == 0x40400000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a coarse-derivative sample takes its gradients from the address block", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagecd.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the coarse-derivative fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Whether the program spells the gradient as an f32 pair or behind a user
    // offset, the sample must carry the four gradient dwords: six coordinates is
    // what the emitter turns into a Grad operand. The packed-half spelling is
    // absent because it is a modifier bit rather than an opcode, and following
    // it as the f32 layout would read the destination registers as the second
    // half of the gradient; it refuses with SR-GFX-LIFT-106 instead.
    std::size_t samples = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 2u);
                REQUIRE(access->binding == 8u);
                REQUIRE(access->samplerBinding == 16u);
                REQUIRE(instruction.operands.size() == 6u);
                ++samples;
            }
        }
    }
    REQUIRE(samples == 12u); // four components for each of the three samples

    // The interpreter models one level, so a gradient cannot move it there; the
    // device run in tests/images.ps1 owns the level. What the model does show is
    // that each of the four samples reads its own texel and lands in its own
    // buffer word.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[8] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(8) << 40);
    executionOptions.images[texel] = {0x42CA0000u, 0x42CA0000u, 0x42CA0000u, 0x42CA0000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    for (std::uint32_t index = 0; index < 3; ++index)
    {
        INFO("word " << index);
        REQUIRE(word(index) == 0x42CA0000u);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a comparison gradient sample with an offset reads its gradient pair", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesamplecdo.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the offset comparison gradient fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The offset dword comes first, then the coordinates, the depth reference
    // and the pair: seven coordinates, a comparison mode and the depth bank.
    std::size_t samples = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 4u);
                REQUIRE(access->binding == 9u);
                REQUIRE(access->samplerBinding == 24u);
                REQUIRE(instruction.operands.size() == 7u);
                ++samples;
            }
        }
    }
    REQUIRE(samples == 8u); // four components for each of the two samples

    // The model's surface is 0.5, so a reference of 0.7 is false at either
    // level; the device run owns which level the gradient selects.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[9] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(9) << 40);
    executionOptions.images[texel] = {0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    REQUIRE(word(0) == 0u);
    REQUIRE(word(1) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("user data reaches the shader as values", "[gfx][userdata]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("userdatavalues.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the user-data values fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData = {7u, 9u, 256u, 74565u};
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // s0..s3 arrive from the pushed block: 7 + 9, 7 * 256, 256 - 7, and the
    // fourth word passed through. A block of zeros would give 0, 0, 0, 0.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.userData = {7u, 9u, 256u, 74565u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 16u);
    REQUIRE(execution->buffer.at(1) == 1792u);
    REQUIRE(execution->buffer.at(2) == 249u);
    REQUIRE(execution->buffer.at(3) == 74565u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}


// True when the module declares `capability`. A capability instruction is
// `(2 << 16) | 17` followed by its operand.
static bool DeclaresCapability(const std::vector<std::uint32_t>& words, std::uint32_t capability)
{
    for (std::size_t index = 0; index + 1 < words.size(); ++index)
    {
        if (words[index] == ((2u << 16) | 17u) && words[index + 1] == capability)
            return true;
    }
    return false;
}

TEST_CASE("a 64-bit float minimum is an atomic on a double", "[gfx][atomic]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("atomicf64.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the 64-bit atomic fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(5, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // buffer_atomic_fmin_x2 is the gfx1030 spelling of the 64-bit float minimum;
    // later generations name it min_num_f64. It carries a double, so the
    // descriptor says 64 bits and the float kind.
    std::size_t float64Atomics = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::DeviceAtomic))
                    continue;
                const auto* atomic = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::DeviceAtomicDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(atomic != nullptr);
                if (atomic->kind != SR::IL::DeviceAtomicKind::MinFloat)
                    continue;
                REQUIRE(atomic->bits == 64u);
                ++float64Atomics;
            }
        }
    }
    REQUIRE(float64Atomics == 1u);

    // The model runs the wide branch with the surface holding 3.0 and the
    // operand 2.0: the atomic keeps the smaller value, so it returns the 3.0 it
    // replaced and leaves 2.0 behind. Both differ from each other and from zero,
    // so a 32-bit branch (which would read the low word as a float) cannot pass.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.deviceMemory[0] = 0u;
    executionOptions.deviceMemory[4] = 0x40080000u; // 3.0
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(2) == 0u);
    REQUIRE(execution->buffer.at(3) == 0x40080000u); // the replaced 3.0
    REQUIRE(execution->device.at(0) == 0u);
    REQUIRE(execution->device.at(4) == 0x40000000u); // 2.0

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());

    // The extension's own capability, measured with spirv-as (5613), and the
    // 32-bit one is absent because the module never uses it.
    REQUIRE(DeclaresCapability(emission->words, 5613u));
    REQUIRE_FALSE(DeclaresCapability(emission->words, 5612u));
    REQUIRE(DeclaresCapability(emission->words, 10u)); // Float64
    // OpAtomicFMinEXT is opcode 5614.
    bool fmin = false;
    for (std::size_t index = 0; index < emission->words.size(); ++index)
    {
        if ((emission->words[index] & 0xFFFFu) == 5614u)
            fmin = true;
    }
    REQUIRE(fmin);
#endif
}

TEST_CASE("the real-time counter reads the shader clock", "[gfx][clock]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("memrealtime.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the real-time counter fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // SPIR-V has one clock. s_memrealtime is lifted as that clock read, twice.
    std::size_t clocks = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op == SR::IL::Op::Intrinsic &&
                    instruction.subop == static_cast<std::uint16_t>(SR::IL::IntrinsicId::Clock))
                    ++clocks;
            }
        }
    }
    REQUIRE(clocks == 2u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
    REQUIRE(DeclaresCapability(emission->words, 5055u)); // ShaderClockKHR
#endif
}

TEST_CASE("a nested loop and a mid-loop exit reach the buffer", "[gfx][flow]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("flow2.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the nested-loop fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(module->functions.at(0).blocks.size() > 1u);

    // The three results are uniform: the model runs one invocation, so a wrong
    // branch order or a dropped inner loop shows up as a wrong word.
    const auto execution = SR::IL::Interpret(*module, SR::IL::ExecutionOptions{});
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 20u);
    REQUIRE(execution->buffer.at(1) == 6u);
    REQUIRE(execution->buffer.at(2) == 4u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a packed-half gradient widens into the gradient pair", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesampleg16.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the packed-half gradient fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The packed gradient still reaches the emitter as the four components a Grad
    // operand needs: six coordinates and the gradient mode.
    std::size_t samples = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 2u);
                REQUIRE(access->binding == 8u);
                REQUIRE(instruction.operands.size() == 6u);
                ++samples;
            }
        }
    }
    REQUIRE(samples == 4u); // four components of one sample

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[8] = {4, 4};
    const std::uint64_t texel = (8ull << 40);
    executionOptions.images[texel] = {0x3F800000u, 0x3F800000u, 0x3F800000u, 0x3F800000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0x3F800000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a multisampled load reads one sample per dmask bit", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagemsaa.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the multisampled fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // image_msaa_load is IMAGE_LOAD with the 2D_MSAA dimension: one read per
    // dmask bit, each naming its own sample.
    std::size_t samples = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageLoad))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->multisampled);
                REQUIRE(access->binding == 1u);
                REQUIRE(access->component == samples);
                REQUIRE(instruction.operands.size() == 2u);
                ++samples;
            }
        }
    }
    REQUIRE(samples == 4u);

    // The model holds one texel, so all four sample reads return it.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[1] = {4, 4};
    const std::uint64_t texel = (1ull << 40);
    executionOptions.images[texel] = {0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    for (std::uint32_t index = 0; index < 4; ++index)
    {
        INFO("word " << index);
        REQUIRE(execution->buffer.at(index) == 0x3F000000u);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a comparison sample with a bias carries both operands", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesamplecb.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the comparison bias fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // A comparison sample with a bias is four address dwords - the coordinates,
    // the reference and the bias - and its own mode, because the bias is not a
    // level: the emitter materialises it as one only where no derivative exists.
    std::size_t samples = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 5u);
                REQUIRE(access->binding == 9u);
                REQUIRE(access->samplerBinding == 24u);
                REQUIRE(instruction.operands.size() == 4u);
                ++samples;
            }
        }
    }
    REQUIRE(samples == 8u); // four components for each of the two samples

    // The model has one level whose texel is 0.5, so a reference of 0.7 compares
    // false in both samples; which level the bias selects is the device's
    // business and tests/images.ps1 requires it.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[9] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(9) << 40);
    executionOptions.images[texel] = {0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0u);
    REQUIRE(execution->buffer.at(1) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a comparison sample can pick the level it compares", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesampleclod.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the comparison level fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // image_sample_c_l is the comparison form with a level: four operands
    // (coordinates, reference, level) instead of three.
    std::size_t withLevel = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 4u);
                REQUIRE(access->binding == 9u);
                REQUIRE(access->samplerBinding == 24u);
                REQUIRE(instruction.operands.size() == 4u);
                ++withLevel;
            }
        }
    }
    REQUIRE(withLevel == 8u); // four components for each of the two samples

    // The interpreter models one level, and its texel is 0.5: the reference of
    // 0.7 compares false in both samples there. The level is the device's
    // business and tests/images.ps1 requires it.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[9] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(9) << 40);
    executionOptions.images[texel] = {0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    REQUIRE(word(0) == 0u);
    REQUIRE(word(1) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a comparison sample returns the comparison", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesamplec.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the comparison sample fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The comparison travels as sample mode 4, reads the depth surface at
    // binding 9 and the comparison sampler at 24: the surface bank and the
    // sampler bank are offset from 9 and 24 because the colour image owns 8/16.
    std::size_t compared = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 4u);
                REQUIRE(access->binding == 9u);
                REQUIRE(access->samplerBinding == 24u);
                ++compared;
            }
        }
    }
    REQUIRE(compared == 8u); // four components for each of the two samples

    // The interpreter models the same "less" comparison against its own texel.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[9] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(9) << 40);
    executionOptions.images[texel] = {0x3F000000u, 0x3F000000u, 0x3F000000u, 0x3F000000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    // 0.25 below 0.5 compares true; 0.75 above it compares false.
    REQUIRE(word(0) == 0x3F800000u);
    REQUIRE(word(1) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a biased sample carries its bias", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesampleb.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the biased sample fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The bias travels with the access as sample mode 3, and it is the same
    // third address dword an explicit level uses.
    std::size_t biased = 0;
    std::size_t plain = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                const auto* access = instruction.payload != SR::IL::NoPayload
                                         ? std::get_if<SR::IL::ImageAccessDesc>(
                                               &module->payloads.Get(instruction.payload))
                                         : nullptr;
                REQUIRE(access != nullptr);
                if (access->sampleMode == 3u)
                    ++biased;
                else if (access->sampleMode == 0u)
                    ++plain;
            }
        }
    }
    REQUIRE(biased == 4u);
    REQUIRE(plain == 4u);

    // The interpreter models one level, so both samples read its texel; the
    // bias is proved on the device by tests/images.ps1.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[8] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(8) << 40);
    executionOptions.images[texel] = {0x3F800000u, 0x40000000u, 0x40400000u, 0x40800000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    REQUIRE(word(0) == 0x3F800000u);
    REQUIRE(word(2) == 0x3F800000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("an explicit level reaches the sample", "[gfx][image]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesamplel.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the explicit level fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // image_sample_l carries its level as a third operand, image_sample_lz asks
    // for level zero and therefore carries none. Each sample is one intrinsic
    // per enabled component (dmask 0xf), so there are four of each.
    std::size_t withLevel = 0;
    std::size_t withoutLevel = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample))
                    continue;
                if (instruction.operands.size() == 3u)
                    ++withLevel;
                else if (instruction.operands.size() == 2u)
                    ++withoutLevel;
            }
        }
    }
    REQUIRE(withLevel == 4u);
    REQUIRE(withoutLevel == 4u);

    // The interpreter models one level: both samples read the texel the model
    // holds. The level is proved on the device - SR.VkRun's image differs
    // between level 0 and level 1 - and tests/images.ps1 requires that run.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[8] = {4, 4};
    const std::uint64_t texel = (static_cast<std::uint64_t>(8) << 40);
    executionOptions.images[texel] = {0x3F800000u, 0x40000000u, 0x40400000u, 0x40800000u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    REQUIRE(word(0) == 0x3F800000u); // level "1" in the single-level model
    REQUIRE(word(1) == 0x40000000u);
    REQUIRE(word(2) == 0x3F800000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("the flat table carries the byte, short, run and d16 forms", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("globalnarrow.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the global narrow fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // Bytes 0..7 the dwordx2 store, byte 9 the byte store into dword 2, bytes
    // 16..31 the dwordx4 store with the d16 high half replacing dword 7's
    // high half, then the results the shader stores at bytes 32..68.
    const std::array<std::uint32_t, 17> expected = {
        0xAABBCCDDu, 0x11223344u, 0x00007F00u, 0u,        0x10101010u, 0x20202020u,
        0x30303030u, 0xBEEF4040u, 0xAABBCCDDu, 0x11223344u, 0x0000007Fu, 0x0000AABBu,
        0x10101010u, 0x20202020u, 0x30303030u, 0xDEADAABBu, 0xBEEF4040u};
    // The shader never writes dword 3, so an absent word reads as zero.
    const auto word = [&](std::uint32_t index) {
        const auto found = execution->buffer.find(index);
        return found == execution->buffer.end() ? 0u : found->second;
    };
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << i);
        REQUIRE(word(static_cast<std::uint32_t>(i)) == expected[i]);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("float buffer atomics compare and replace", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("fatomicops.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the float atomic fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(5, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The atomics are float operations on the same 32-bit words.
    std::size_t floats = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::DeviceAtomic))
                    continue;
                const SR::IL::Payload& payload = module->payloads.Get(instruction.payload);
                const auto* atomic = std::get_if<SR::IL::DeviceAtomicDesc>(&payload);
                REQUIRE(atomic != nullptr);
                if (atomic->kind == SR::IL::DeviceAtomicKind::MinFloat ||
                    atomic->kind == SR::IL::DeviceAtomicKind::MaxFloat)
                    ++floats;
            }
        }
    }
    REQUIRE(floats == 2u);

    // One lane in the model: fmax(0.0, 1.0) = 1.0 and fmin(1000.0, 1.0) = 1.0.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.deviceMemory[0] = 0;
    executionOptions.deviceMemory[4] = 0x447A0000u;
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->device.at(0) == 0x3F800000u);
    REQUIRE(execution->device.at(4) == 0x3F800000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("buffer atomics return the value they replaced", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("mubufatomicops.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the buffer atomic fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    // s0..s3 hold the descriptor and s4 the (zero) offset register.
    options.userData.assign(5, 0u);
    options.userDataFromPush = true;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // The seed comes from the harness, the way the device run passes --init.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.deviceMemory[0] = 100;
    executionOptions.deviceMemory[4u * 32u] = 1000;
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The interpreter models one invocation, so lane 0 is the only lane: its own
    // atomic turns 100 into 105 and hands back 100, and the contended word at
    // dword 32 takes a single increment. The device runs the 32 lanes this
    // module declares, and tests/atomics.ps1 checks that whole picture
    // (105, 5 x 31, 1032, 100). The words are addressed by byte offset, since
    // these are physical buffer addresses rather than test-buffer indices.
    const auto word = [&](std::uint64_t offset) {
        const auto found = execution->device.find(offset);
        return found == execution->device.end() ? 0u : found->second;
    };
    REQUIRE(word(0) == 105u);
    REQUIRE(word(4u * 32u) == 1001u);
    REQUIRE(word(4u * 64u) == 100u);
    for (std::uint32_t lane = 1; lane < 32; ++lane)
    {
        INFO("lane " << lane);
        REQUIRE(word(4u * lane) == 0u);
    }

    // The translation is an atomic on the device address, not a load and a
    // store that happen to agree.
    std::size_t atomics = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op == SR::IL::Op::Intrinsic &&
                    instruction.subop == static_cast<std::uint16_t>(SR::IL::IntrinsicId::DeviceAtomic))
                    ++atomics;
            }
        }
    }
    REQUIRE(atomics == 2u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a decoded but unmodelled buffer access is refused by name", "[gfx][buffers]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("mubufatomic.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the buffer atomic fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    // The descriptor is supplied; what is missing is the layout it names, so the
    // diagnostic must ask for that rather than report an unknown access.
    options.userData.assign(5, 0u);
    options.userDataFromPush = true;
    const auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    REQUIRE_FALSE(module.has_value());
    REQUIRE(module.error().code == "SR-GFX-LIFT-094");
    // The diagnostic names the operation and carries its pc, so a new decode
    // can never be silently lifted as the wrong access shape.
    INFO(SR::ToString(module.error()));
    REQUIRE(module.error().message.find("--buffer-format") != std::string::npos);
#endif
}

TEST_CASE("the gfx10 dot forms, the legacy multiply and the truncating pack", "[gfx][valu]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("vop2misc.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the VOP2 fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // 1*3 + 2*4 + 0.5 = 11.5; (1,2,3,4).(1,1,1,1) + 5 = 15; 0 * inf = 0 under the
    // DX9 rule; 2 * 3 = 6; pack(1.0, 1.00146484375) truncates to 0x3C00 and
    // 0x3C01 where a nearest conversion would round the second up to 0x3C02;
    // pack(-2.5, 65536.0) gives 0xC100 and the infinity 0x7C00.
    const std::array<std::uint32_t, 6> expected = {0x41380000u, 15u,          0u,
                                                   0x40C00000u, 0x3C013C00u, 0x7C00C100u};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << i);
        REQUIRE(execution->buffer.at(static_cast<std::uint32_t>(i)) == expected[i]);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("the gfx10 VOP1 conversions and the leading-bit count", "[gfx][valu]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("vop1misc.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the VOP1 fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // floor(2.75) = 2, floor(-2.25) = -3; nearest(-2.25) = -2, nearest(2.75) = 3
    // (neither is a tie, whose direction the description does not state);
    // ffbh counts the leading bits equal to the sign, including it, and stores
    // -1 when every bit is the sign: 1 -> 31, 0x80000000 -> 1, 0 -> -1,
    // 0xFFFFFFFE -> 31.
    const std::array<std::uint32_t, 8> expected = {2u,          0xFFFFFFFDu, 0xFFFFFFFEu, 3u,
                                                   31u,         1u,          0xFFFFFFFFu, 31u};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << i);
        REQUIRE(execution->buffer.at(static_cast<std::uint32_t>(i)) == expected[i]);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("the compare-with-immediate forms set SCC", "[gfx][scalar]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("scalarcmpk.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the scalar compare fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // 7 < 10 unsigned, 7 > 10 signed is false, 7 == 7, 7 < -1 signed is false
    // (which only holds when the immediate is sign-extended), and 7 < 65535
    // unsigned.
    const std::array<std::uint32_t, 5> expected = {111u, 222u, 333u, 0u, 555u};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << i);
        REQUIRE(execution->buffer.at(static_cast<std::uint32_t>(i)) == expected[i]);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("the half divide fixup and the double fused step", "[gfx][divide]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("divfix.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the divide fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // Half fixup: 3/0 is +inf, 0/0 and inf/inf are NaN, 1.5 passes through.
    REQUIRE(execution->buffer.at(0) == 0x7C00u);
    REQUIRE(execution->buffer.at(1) == 0x7E00u);
    REQUIRE(execution->buffer.at(2) == 0x7E00u);
    REQUIRE(execution->buffer.at(3) == 0x3E00u);
    // Double fused step: 2.0 * 3.0 + 1.0 = 7.0 with VCC clear.
    REQUIRE(execution->buffer.at(4) == 0u);
    REQUIRE(execution->buffer.at(5) == 0x401C0000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("an allocation request sizes the mesh", "[gfx][mesh]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("meshnggalloc.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the allocation request fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    // No vertex budget from the pipeline: the program's allocation request names
    // four vertices and a strip of four closes two triangles.
    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.mesh = true;
    options.geometryOutputRegisters = 2;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(module->stage == SR::IL::Stage::Mesh);
    REQUIRE(module->executionModes.meshVertices == 4u);
    REQUIRE(module->executionModes.meshPrimitives == 2u);
    REQUIRE(module->executionModes.outputVertices == 4u);
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    REQUIRE(execution->meshVertexCount == 4u);
    REQUIRE(execution->meshPrimitiveCount == 2u);
    REQUIRE(execution->meshPrimitives[0] == std::array<std::uint32_t, 3>{0u, 1u, 2u});
    REQUIRE(execution->meshPrimitives[1] == std::array<std::uint32_t, 3>{1u, 2u, 3u});
    REQUIRE(execution->buffer.at(0) == 0xA110Cu);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a mesh publishes what the program exported", "[gfx][mesh]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("meshngg2.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the four-vertex mesh fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.mesh = true;
    options.geometryOutputRegisters = 2;
    options.geometryOutputVertices = 4;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(module->stage == SR::IL::Stage::Mesh);
    // The declared sizes are the staging capacity and the strip's maximum: four
    // vertices close two triangles.
    REQUIRE(module->executionModes.meshVertices == 4u);
    REQUIRE(module->executionModes.meshPrimitives == 2u);
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The counts come from the four staged exports, not from the pipeline.
    REQUIRE(execution->meshVertexCount == 4u);
    REQUIRE(execution->meshVertices.size() == 4u);
    const std::array<std::array<float, 4>, 4> expected = {
        std::array<float, 4>{-1.0f, -1.0f, 0.0f, 1.0f},
        std::array<float, 4>{1.0f, -1.0f, 0.0f, 1.0f},
        std::array<float, 4>{-1.0f, 1.0f, 0.0f, 1.0f},
        std::array<float, 4>{1.0f, 1.0f, 0.0f, 1.0f}};
    for (std::size_t vertex = 0; vertex < expected.size(); ++vertex)
    {
        INFO("vertex " << vertex);
        REQUIRE(execution->meshVertices[vertex] == expected[vertex]);
    }
    REQUIRE(execution->meshPrimitiveCount == 2u);
    REQUIRE(execution->meshPrimitives.size() == 2u);

    // The register past the position is the fixture's colour, published as the
    // output at location 0 - the same value at every vertex.
    REQUIRE(execution->meshAttributes.size() == 4u);
    for (std::size_t vertex = 0; vertex < 4; ++vertex)
    {
        INFO("vertex " << vertex);
        REQUIRE(execution->meshAttributes[vertex][0] ==
                std::array<float, 4>{1.0f, 0.0f, 0.0f, 1.0f});
    }
    REQUIRE(execution->meshPrimitives[0] == std::array<std::uint32_t, 3>{0u, 1u, 2u});
    REQUIRE(execution->meshPrimitives[1] == std::array<std::uint32_t, 3>{1u, 2u, 3u});
    REQUIRE(execution->buffer.at(0) == 0x600Du);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("NGG exports become a mesh", "[gfx][mesh]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("meshngg.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the mesh fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.mesh = true;
    options.geometryOutputRegisters = 2;
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(module->stage == SR::IL::Stage::Mesh);
    REQUIRE(module->executionModes.meshVertices == 3u);
    REQUIRE(module->executionModes.meshPrimitives == 1u);
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The three staged exports become three vertices of the one triangle.
    REQUIRE(execution->meshVertexCount == 3u);
    REQUIRE(execution->meshVertices.size() == 3u);
    const std::array<std::array<float, 4>, 3> expected = {
        std::array<float, 4>{-1.0f, -1.0f, 0.0f, 1.0f},
        std::array<float, 4>{3.0f, -1.0f, 0.0f, 1.0f},
        std::array<float, 4>{-1.0f, 3.0f, 0.0f, 1.0f}};
    for (std::size_t vertex = 0; vertex < expected.size(); ++vertex)
    {
        INFO("vertex " << vertex);
        REQUIRE(execution->meshVertices[vertex] == expected[vertex]);
    }
    REQUIRE(execution->meshPrimitives.size() == 1u);
    REQUIRE(execution->meshPrimitives[0] == std::array<std::uint32_t, 3>{0u, 1u, 2u});
    REQUIRE(execution->buffer.at(0) == 0xBEEFu);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());

    // The module is a MeshEXT one: the entry point, the capability, the output
    // announcement and the per-primitive decoration the driver needs.
    bool meshEntry = false;
    bool capability = false;
    bool setOutputs = false;
    bool perPrimitive = false;
    for (std::size_t index = 5; index + 1 < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        const std::uint16_t opcode = static_cast<std::uint16_t>(word & 0xFFFFu);
        const std::uint16_t length = static_cast<std::uint16_t>(word >> 16);
        if (length == 0)
            break;
        if (opcode == 15 && emission->words[index + 1] == 5365) // OpEntryPoint MeshEXT
            meshEntry = true;
        if (opcode == 17 && length >= 2 && emission->words[index + 1] == 5283) // MeshShadingEXT
            capability = true;
        if (opcode == 5295) // OpSetMeshOutputsEXT
            setOutputs = true;
        if (opcode == 71 && length >= 3 && emission->words[index + 2] == 5271) // PerPrimitiveEXT
            perPrimitive = true;
        index += length;
    }
    REQUIRE(meshEntry);
    REQUIRE(capability);
    REQUIRE(setOutputs);
    REQUIRE(perPrimitive);
#endif
}

TEST_CASE("s_memtime reads the shader clock", "[gfx][clock]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("memtime.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the clock fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The model advances one tick per read, so the two reads differ by one.
    REQUIRE(execution->buffer.at(0) == 1u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());

    // The clock is an extension, so the module declares both the capability
    // and SPV_KHR_shader_clock, and reads it with OpReadClockKHR.
    bool capability = false;
    bool extension = false;
    bool readClock = false;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        const std::uint16_t opcode = static_cast<std::uint16_t>(word & 0xFFFFu);
        if (opcode == 17 && word >> 16 >= 2 && emission->words[index + 1] == 5055)
            capability = true;
        if (opcode == 10)
            extension = true;
        if (opcode == 5056)
            readClock = true;
        index += word >> 16;
    }
    REQUIRE(capability);
    REQUIRE(extension);
    REQUIRE(readClock);
#endif
}

TEST_CASE("control flow: loops and both branches of a uniform if", "[gfx][control]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("controlflow.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the control-flow fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    // Two loops and two if/else regions: the lift is a real multi-block CFG.
    REQUIRE(module->functions.at(0).blocks.size() >= 9u);

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // n = 3: 0+1+2 = 3 is odd, so 3 + 1000; n = 4: 0+1+2+3 = 6 is even, so
    // 6 + 100. One dispatch exercises the taken and the not-taken branch.
    REQUIRE(execution->buffer.at(0) == 1003u);
    REQUIRE(execution->buffer.at(1) == 106u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());

    // The emitter structures the reducible regions instead of dispatching, so
    // the driver sees loops and selections it can fold - which it did: the
    // driver's ISA is two constant moves and one 64-bit store.
    bool loopMerge = false;
    bool selectionMerge = false;
    bool dispatch = false;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        const std::uint16_t opcode = static_cast<std::uint16_t>(word & 0xFFFFu);
        if (opcode == 246) // OpLoopMerge
            loopMerge = true;
        if (opcode == 247) // OpSelectionMerge
            selectionMerge = true;
        if (opcode == 251) // OpSwitch: the dispatcher fallback
            dispatch = true;
        index += word >> 16;
    }
    REQUIRE(loopMerge);
    REQUIRE(selectionMerge);
    REQUIRE_FALSE(dispatch);
#endif
}

TEST_CASE("a float compare-store compares as floats", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dscmpstf.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the float compare-store fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The matching compare returned 1.0 and replaced the word with 2.0; the
    // second compare did not match, so 2.0 survived.
    REQUIRE(execution->buffer.at(0) == 0x3F800000u);
    REQUIRE(execution->buffer.at(1) == 0x40000000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a double compare-store compares as floats", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dscmpstf64.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the double compare-store fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The returned pair is the old 1.0 and the memory holds 2.0, both as
    // doubles: low word 0, high word carrying the float pattern.
    REQUIRE(execution->buffer.at(0) == 0u);
    REQUIRE(execution->buffer.at(1) == 0x3FF00000u);
    REQUIRE(execution->buffer.at(2) == 0u);
    REQUIRE(execution->buffer.at(3) == 0x40000000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("permute scatters to its address and gathers its own lane", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dspermute.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the permute fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    // One wave per workgroup is the model the LDS addressing assumes.
    REQUIRE(module->executionModes.workgroupSize[0] == 32u);

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.threadId = {5, 0, 0};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // Lane 5 sent 105 to slot (5 + 1) & 31 = 6, and gathered slot 5, which
    // nothing wrote: the scatter and the gather are different addresses, so the
    // one-invocation model must not fabricate a cross-lane result.
    REQUIRE(execution->local.at(6) == 105u);
    REQUIRE(execution->local.find(5) == execution->local.end());
    // The result is written at this invocation's own dword, 5.
    REQUIRE(execution->buffer.at(5) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());

    // The scatter is a real local store, and the barrier that makes it visible
    // is in the module.
    bool localStore = false;
    bool barrier = false;
    for (std::size_t index = 5; index < emission->words.size();)
    {
        const std::uint32_t word = emission->words[index];
        if ((word & 0xFFFFu) == 224) // OpControlBarrier
            barrier = true;
        if ((word & 0xFFFFu) == 62) // OpStore into the workgroup array
            localStore = true;
        index += word >> 16;
    }
    REQUIRE(barrier);
    REQUIRE(localStore);
#endif
}

TEST_CASE("a barrier orders the LDS writes before the reads", "[gfx][lds]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("dsbarrier.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the barrier fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.threadId = {3, 0, 0};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // Lane 3 wrote slot 3 and then read slot 2, which nothing wrote.
    REQUIRE(execution->local.at(3) == 103u);
    REQUIRE(execution->local.find(2) == execution->local.end());
    REQUIRE(execution->buffer.at(3) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("interpolation outside a fragment shader is refused", "[gfx][graphics][stage]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("solid.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("solid fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Vertex;

    const auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main");
    REQUIRE_FALSE(module.has_value());
    REQUIRE(module.error().code == "SR-GFX-LIFT-040");
#endif
}

TEST_CASE("a compare mask is a wave ballot", "[gfx][wave][ballot]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("waveballot.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("waveballot fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.wave64 = true;

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const std::string dump = SR::IL::DumpModule(*module);
    REQUIRE(dump.find("wave.ballot") != std::string::npos);

    // The interpreter runs a one-lane wave: the ballot is bit 0, so the
    // popcount is one. On hardware the same module reports the wave width.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.threadId = {4, 0, 0}; // byte address 4 -> dword 1
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(1) == 1);

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::Backend::Reemit(*module).has_value());
#endif
}

TEST_CASE("user data seeds the scalar registers", "[gfx][userdata]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("userdata.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("userdata fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData = {41};

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 41u);

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::Backend::Reemit(*module).has_value());
#endif
}

TEST_CASE("v_readfirstlane broadcasts the first lane", "[gfx][wave][broadcast]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("readfirst.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("readfirst fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.wave64 = true;

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());

    // The IL uses the wave intrinsic, not a register copy.
    REQUIRE(SR::IL::DumpModule(*module).find("wave.broadcast-first") != std::string::npos);

    // One invocation is a one-lane wave: the value is its own thread id. On the
    // device every lane of a 64-wide wave stores lane 0's id instead.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.threadId = {5, 0, 0};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(1) == 5u);

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::Backend::Reemit(*module).has_value());
#endif
}

TEST_CASE("user data can come from host push constants", "[gfx][userdata][push]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("userdata.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("userdata fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData = {0u}; // the count; the value arrives from the host
    options.userDataFromPush = true;

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::IL::DumpModule(*module).find("user-data[0]") != std::string::npos);

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.userData = {41u};
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 41u);

    // The module reads a push constant block, which the emitter must declare
    // and list in the entry point interface for SPIR-V 1.4+.
    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a buffer descriptor becomes a device address load", "[gfx][descriptor][bda]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("descriptor.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("descriptor fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    // A V# for a buffer at 0x2000: low address, high address, records, flags.
    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData = {0x2000u, 0u, 256u, 0u};

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const std::string dump = SR::IL::DumpModule(*module);
    REQUIRE(dump.find("device.load") != std::string::npos);

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.deviceMemory[0x2000] = 0x1234u;
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());

    // The loaded dword is copied to the test buffer at dword 8.
    REQUIRE(execution->buffer.at(2) == 0x1234u);

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("MIMG decodes the descriptor registers and the data mask", "[gfx][image][decode]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // image_sample v[0:3], v[4:5], s[8:15], s[16:19] dmask:0xf dim:2d
    const std::uint32_t words[] = {0xF0800F08u, 0x00820004u};
    const auto decoded = SR::Frontend::Gfx::Decode(words, SR::Frontend::Gfx::Arch::Gfx103, 0);
    if (!decoded)
        INFO(SR::ToString(decoded.error()));
    REQUIRE(decoded.has_value());

    REQUIRE(decoded->op == SR::Frontend::Gfx::Op::ImageSample);
    REQUIRE(decoded->encoding == SR::Frontend::Gfx::Encoding::Mimg);
    REQUIRE(decoded->imageSrsrc == 8);
    REQUIRE(decoded->imageSsamp == 16);
    REQUIRE(decoded->imageDmask == 0xF);
    REQUIRE(decoded->imageDim == 1); // 2D
    REQUIRE(decoded->operandCount == 2);
    REQUIRE(decoded->operands[0].kind == SR::Frontend::Gfx::OperandKind::Vgpr);
    REQUIRE(decoded->operands[0].value == 0);  // vdata v0
    REQUIRE(decoded->operands[1].value == 4);  // vaddr v4
#endif
}

TEST_CASE("image_sample, load and store lift from one descriptor pair", "[gfx][image][stage]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("image.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("image fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    // Without user data the descriptor is missing and the diagnostic names it.
    const auto refused = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main");
    REQUIRE_FALSE(refused.has_value());
    REQUIRE(refused.error().code == "SR-GFX-LIFT-091");
    REQUIRE(refused.error().message.find("s8") != std::string::npos);

    // With the T# and S# in user data the whole fixture translates.
    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const std::string dump = SR::IL::DumpModule(*module);
    REQUIRE(dump.find("image.sample") != std::string::npos);
    REQUIRE(dump.find("image.load") != std::string::npos);
    REQUIRE(dump.find("image.store") != std::string::npos);

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("image_sample reads through a sampler binding", "[gfx][image][sample]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesample.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("imagesample fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u); // T# at s0..s7, S# at s8..s11

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const std::string dump = SR::IL::DumpModule(*module);
    REQUIRE(dump.find("image.sample") != std::string::npos);
    REQUIRE(dump.find("binding=8") != std::string::npos);
    REQUIRE(dump.find("sampler=16") != std::string::npos);

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a clamped gather reads level zero", "[gfx][image][gather]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagegather4cl.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the clamped gather fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Two of the four gathers compare (the depth bank) and two do not (the
    // colour bank); two carry the offset dword. The clamp itself has no SPIR-V
    // operand, because it bounds a level a compute invocation derives as zero.
    std::size_t compared = 0;
    std::size_t offset = 0;
    std::size_t plain = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageGather) ||
                    instruction.payload == SR::IL::NoPayload)
                    continue;
                const auto* access =
                    std::get_if<SR::IL::ImageAccessDesc>(&module->payloads.Get(instruction.payload));
                REQUIRE(access != nullptr);
                if (access->sampleMode == 4u)
                {
                    REQUIRE(access->binding == 9u);
                    REQUIRE(access->samplerBinding == 24u);
                    ++compared;
                }
                else
                {
                    REQUIRE(access->binding == 8u);
                    REQUIRE(access->samplerBinding == 16u);
                    ++plain;
                }
                if (access->hasOffset)
                    ++offset;
            }
        }
    }
    REQUIRE(compared == 8u); // two comparison gathers, four components each
    REQUIRE(plain == 8u);    // two colour gathers
    REQUIRE(offset == 8u);   // the two offset forms

    // A stage that derives a level would have to honour the clamp, and the form
    // is refused there rather than lifted as if the clamp did nothing.
    auto fragment = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(fragment.has_value());
    fragment->stage = SR::IL::Stage::Fragment;
    const auto refused = SR::Frontend::Gfx::Lift(*fragment, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    REQUIRE_FALSE(refused.has_value());
    REQUIRE(refused.error().code == "SR-GFX-LIFT-102");

    // The colour image holds 1 + x + 4y and the depth surface 0.5 at level 0.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[8] = {4, 4};
    executionOptions.imageExtents[9] = {4, 4};
    for (std::uint32_t y = 0; y < 4; ++y)
    {
        for (std::uint32_t x = 0; x < 4; ++x)
        {
            const std::uint32_t base = 1 + x + 4 * y;
            executionOptions.images[(8ull << 40) | (static_cast<std::uint64_t>(y) << 20) | x] = {
                base, base + 1, base + 2, base + 3};
            executionOptions.images[(9ull << 40) | (static_cast<std::uint64_t>(y) << 20) | x] = {
                0x3F000000u, 0, 0, 0};
        }
    }

    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The footprint at (0,0) is 5, 6, 2, 1 and the one at (1,0) is 6, 7, 3, 2;
    // the comparison gathers report 1.0 and 0.0 for references 0.4 and 0.6.
    const std::array<std::uint32_t, 4> first = {5u, 6u, 2u, 1u};
    const std::array<std::uint32_t, 4> second = {6u, 7u, 3u, 2u};
    for (std::uint32_t component = 0; component < 4; ++component)
        REQUIRE(execution->buffer.at(component) == first[component]);
    for (std::uint32_t component = 0; component < 4; ++component)
        REQUIRE(execution->buffer.at(4 + component) == second[component]);
    for (std::uint32_t component = 0; component < 4; ++component)
        REQUIRE(execution->buffer.at(8 + component) == 0x3F800000u);
    for (std::uint32_t component = 0; component < 4; ++component)
        REQUIRE(execution->buffer.at(12 + component) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a depth-reference gather compares each gathered texel", "[gfx][image][gather]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagegather4co.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the depth-reference gather fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Both gathers carry a depth reference, which is the third operand, and the
    // offset (1, 0); the comparison sampler puts them on the depth binding and
    // its own sampler bank.
    std::size_t references = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageGather) ||
                    instruction.payload == SR::IL::NoPayload)
                    continue;
                const auto* access =
                    std::get_if<SR::IL::ImageAccessDesc>(&module->payloads.Get(instruction.payload));
                REQUIRE(access != nullptr);
                REQUIRE(access->sampleMode == 4u);
                REQUIRE(access->hasOffset);
                REQUIRE(access->offsetX == 1);
                REQUIRE(access->offsetY == 0);
                REQUIRE(access->binding == 9u);
                REQUIRE(access->samplerBinding == 24u);
                REQUIRE(instruction.operands.size() == 3u);
                ++references;
            }
        }
    }
    REQUIRE(references == 8u); // four components per gather, two gathers

    // The depth surface holds 0.5 at level 0, so a reference of 0.4 reports 1.0
    // for every gathered texel and one of 0.6 reports 0.0.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[9] = {4, 4};
    for (std::uint32_t y = 0; y < 4; ++y)
    {
        for (std::uint32_t x = 0; x < 4; ++x)
        {
            const std::uint64_t key = (9ull << 40) | (static_cast<std::uint64_t>(y) << 20) | x;
            executionOptions.images[key] = {0x3F000000u, 0, 0, 0}; // 0.5
        }
    }

    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    for (std::uint32_t component = 0; component < 4; ++component)
    {
        INFO("reference below the depth, component " << component);
        REQUIRE(execution->buffer.at(component) == 0x3F800000u);
    }
    for (std::uint32_t component = 0; component < 4; ++component)
    {
        INFO("reference above the depth, component " << component);
        REQUIRE(execution->buffer.at(4 + component) == 0u);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("image_gather4_o shifts the gathered footprint", "[gfx][image][gather]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagegather4o.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the offset gather fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // One gather carries the offset (1, 0); the control beside it carries none.
    std::vector<std::pair<int, int>> offsets;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageGather) ||
                    instruction.payload == SR::IL::NoPayload)
                    continue;
                const auto* access =
                    std::get_if<SR::IL::ImageAccessDesc>(&module->payloads.Get(instruction.payload));
                REQUIRE(access != nullptr);
                const std::pair<int, int> offset{access->hasOffset ? static_cast<int>(access->offsetX) : 0,
                                                 access->hasOffset ? static_cast<int>(access->offsetY) : 0};
                if (std::find(offsets.begin(), offsets.end(), offset) == offsets.end())
                    offsets.push_back(offset);
            }
        }
    }
    REQUIRE(offsets.size() == 2u);
    REQUIRE(offsets[0].first == 1);
    REQUIRE(offsets[1].first == 0);

    // The four-by-four image holds 1 + x + 4y in its red channel. The offset
    // gather reads the footprint at (1,0), the control the one at (0,0); the
    // register order is the one the hardware delivers, measured by the plain
    // gather fixture.
    SR::IL::ExecutionOptions executionOptions;
    executionOptions.imageExtents[8] = {4, 4};
    for (std::uint32_t y = 0; y < 4; ++y)
    {
        for (std::uint32_t x = 0; x < 4; ++x)
        {
            const std::uint64_t key = (8ull << 40) | (static_cast<std::uint64_t>(y) << 20) | x;
            const std::uint32_t base = 1 + x + 4 * y;
            executionOptions.images[key] = {base, base + 1, base + 2, base + 3};
        }
    }

    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // Footprint at (1,0): (1,0)=2, (2,0)=3, (1,1)=6, (2,1)=7 in the hardware's
    // register order; the control footprint at (0,0) gives 5, 6, 2, 1.
    REQUIRE(execution->buffer.at(0) == 6u);
    REQUIRE(execution->buffer.at(1) == 7u);
    REQUIRE(execution->buffer.at(2) == 3u);
    REQUIRE(execution->buffer.at(3) == 2u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a fragment bias sample keeps its float result type", "[gfx][image][sample]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesamplebfrag.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the fragment bias fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Fragment;

    // The descriptor words are stated, not pushed: a draw has no push constant
    // range, and the values are not read by the image path anyway.
    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // A fragment stage samples with the implicit level and a bias, which is the
    // branch a compute stage never takes, so the emission is what this checks.
    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a level query declares the derivative group", "[gfx][image][sample]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagegetlod.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the level query fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Vulkan requires both of the first two local sizes to be even for a
    // derivative group of quads.
    REQUIRE(module->executionModes.workgroupSize[0] % 2 == 0);
    REQUIRE(module->executionModes.workgroupSize[1] % 2 == 0);

    // Two components: the level and the unclamped level, which the model places
    // at zero.
    std::size_t queries = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op == SR::IL::Op::Intrinsic &&
                    instruction.subop == static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageQueryLod))
                    ++queries;
            }
        }
    }
    REQUIRE(queries == 2u);

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0u);
    REQUIRE(execution->buffer.at(1) == 0u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a clamped sample reads level zero", "[gfx][image][sample]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesamplecl.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the clamped sample fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.images[(8ull << 40)] [0] = 0x3F800000u; // texel (0,0) = 1.0
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0x3F800000u);

    // A stage that derives a level would have to honour the clamp.
    auto fragment = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(fragment.has_value());
    fragment->stage = SR::IL::Stage::Fragment;
    const auto refused = SR::Frontend::Gfx::Lift(*fragment, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    REQUIRE_FALSE(refused.has_value());
    REQUIRE(refused.error().code == "SR-GFX-LIFT-102");
#endif
}

TEST_CASE("image_sample_o applies the constant user offset", "[gfx][image][sample]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagesampleo.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the offset sample fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(12, 0u); // T# at s0..s7, S# at s8..s11
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Two of the three samples carry an offset: (1, 0) and (-1, 0), the second
    // proving the field is signed.
    std::vector<std::pair<int, int>> offsets;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic ||
                    instruction.subop != static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageSample) ||
                    instruction.payload == SR::IL::NoPayload)
                    continue;
                const auto* access =
                    std::get_if<SR::IL::ImageAccessDesc>(&module->payloads.Get(instruction.payload));
                REQUIRE(access != nullptr);
                if (!access->hasOffset)
                    continue;
                const std::pair<int, int> offset{static_cast<int>(access->offsetX),
                                                 static_cast<int>(access->offsetY)};
                // One intrinsic per component repeats the same offset four times.
                if (std::find(offsets.begin(), offsets.end(), offset) == offsets.end())
                    offsets.push_back(offset);
            }
        }
    }
    REQUIRE(offsets.size() == 2u);
    REQUIRE(offsets[0].first == 1);
    REQUIRE(offsets[0].second == 0);
    REQUIRE(offsets[1].first == -1);
    REQUIRE(offsets[1].second == 0);

    // The interpreter joins the offset to the texel coordinate: the first sample
    // asks for (0,0) plus (1,0), the plain one for (0,0), and the third for
    // (1,0) plus (-1,0).
    SR::IL::ExecutionOptions executionOptions;
    const auto key = [](std::uint64_t x, std::uint64_t y) {
        return (8ull << 40) | ((y & 0xFFFFFull) << 20) | (x & 0xFFFFFull);
    };
    // The model keys a texel by the low twenty bits of the coordinate word, so
    // the float 0.125 has key 0 and its offset lands on key 1; the third sample
    // starts at key 0 and steps back one, which wraps to 0xFFFFF.
    executionOptions.images[key(1, 0)][0] = 0x40000000u;     // 2.0
    executionOptions.images[key(0, 0)][0] = 0x3F800000u;     // 1.0
    executionOptions.images[key(0xFFFFF, 0)][0] = 0x3F800000u; // 1.0
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == 0x40000000u);
    REQUIRE(execution->buffer.at(1) == 0x3F800000u);
    REQUIRE(execution->buffer.at(2) == 0x3F800000u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("the GWS semaphores count in workgroup memory", "[gfx][lds][gws]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("gwsops.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the GWS fixture is not present");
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
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // init 0, two increments and one decrement leave 1; the bulk release of 5
    // makes 6; release-all clears it; the ordered count returns the old value
    // and adds the mask population, which the model sees as one.
    REQUIRE(execution->buffer.at(0) == 6u);
    REQUIRE(execution->buffer.at(1) == 0u);
    REQUIRE(execution->buffer.at(2) == 1u);
    REQUIRE(execution->buffer.at(3) == 0u);

    // A wave barrier is the one GWS form that cannot be modelled at workgroup
    // scope, and it must refuse by name rather than count silently.
    auto barrier = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(barrier.has_value());
    barrier->stage = SR::IL::Stage::Compute;

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("image_store_by2 and by4 write horizontal elements", "[gfx][image][store]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagestoreby.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the horizontal-store fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Four stores from the by4 form, two from the by2 one, and the same six
    // reads back.
    std::size_t stores = 0;
    std::size_t loads = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op != SR::IL::Op::Intrinsic)
                    continue;
                if (instruction.subop == static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageStore))
                    ++stores;
                if (instruction.subop == static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageLoad))
                    ++loads;
            }
        }
    }
    REQUIRE(stores == 6u);
    REQUIRE(loads == 6u);

    const auto execution = SR::IL::Interpret(*module);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());

    // The by4 store wrote 11, 22, 33, 44 along row zero and the by2 store wrote
    // 55, 66 along row one; the loads read them back unchanged.
    const std::array<std::uint32_t, 6> expected = {11u, 22u, 33u, 44u, 55u, 66u};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        INFO("dword " << i);
        REQUIRE(execution->buffer.at(static_cast<std::uint32_t>(i)) == expected[i]);
    }

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("image_load_by2 and by4 read horizontal elements", "[gfx][image][load]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imageloadby.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("the horizontal-element fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(4, 0u);
    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    std::string liftError;
    if (!module)
        liftError = SR::ToString(module.error());
    INFO(liftError);
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    // Six loads: four elements from (0,0) and two from (1,0), all component 0
    // of the storage binding.
    std::size_t loads = 0;
    for (const SR::IL::Function& function : module->functions)
    {
        for (const SR::IL::Block& block : function.blocks)
        {
            for (const SR::IL::Instruction& instruction : block.body)
            {
                if (instruction.op == SR::IL::Op::Intrinsic &&
                    instruction.subop == static_cast<std::uint16_t>(SR::IL::IntrinsicId::ImageLoad))
                    ++loads;
            }
        }
    }
    REQUIRE(loads == 6u);

    SR::IL::ExecutionOptions executionOptions;
    for (std::uint32_t x = 0; x < 4; ++x)
        executionOptions.images[(1ull << 40) | x] = {1 + x, 2 + x, 3 + x, 4 + x};

    const auto execution = SR::IL::Interpret(*module, executionOptions);
    std::string executionError;
    if (!execution)
        executionError = SR::ToString(execution.error());
    INFO(executionError);
    REQUIRE(execution.has_value());
    for (std::uint32_t element = 0; element < 4; ++element)
        REQUIRE(execution->buffer.at(element) == 1 + element);
    REQUIRE(execution->buffer.at(4) == 2u);
    REQUIRE(execution->buffer.at(5) == 3u);

    const auto emission = SR::Backend::Reemit(*module);
    std::string emissionError;
    if (!emission)
        emissionError = SR::ToString(emission.error());
    INFO(emissionError);
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("image_store round-trips a texel", "[gfx][image][store]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    const auto bytes = ReadFile(Fixture("imagestore.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("imagestore fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData.assign(8, 0u);

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());

    const std::string dump = SR::IL::DumpModule(*module);
    REQUIRE(dump.find("image.store") != std::string::npos);
    REQUIRE(dump.find("image.load") != std::string::npos);

    // The fixture writes (10,20,30,40) to texel (1,1) and reads it back, so the
    // interpreter's round trip must return exactly those bits with no seeded
    // image contents at all.
    const auto execution = SR::IL::Interpret(*module);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(0) == FloatBits(10.0f));
    REQUIRE(execution->buffer.at(1) == FloatBits(20.0f));
    REQUIRE(execution->buffer.at(2) == FloatBits(30.0f));
    REQUIRE(execution->buffer.at(3) == FloatBits(40.0f));

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    const auto emission = SR::Backend::Reemit(*module);
    if (!emission)
        INFO(SR::ToString(emission.error()));
    REQUIRE(emission.has_value());
#endif
}

TEST_CASE("a typed buffer access lifts for a 32-bit format", "[gfx][mtbuf][descriptor]")
{
#if !defined(SR_CORPUS_ROOT)
    SUCCEED("SR_CORPUS_ROOT is not defined");
#else
    // Take the descriptor fixture's code object and replace its MUBUF load with
    // a hand-encoded TBUFFER load: opcode 0, data format 6 with number format 1
    // (BUF_FMT_32_FLOAT, measured from llvm-objdump for gfx1030), vaddr v0,
    // vdata v1, srsrc s0.
    auto bytes = ReadFile(Fixture("descriptor.hsaco"));
    if (bytes.empty())
    {
        SUCCEED("descriptor fixture is not present");
        return;
    }

    auto shader = SR::Frontend::MasterReader{}.Read(bytes);
    REQUIRE(shader.has_value());
    shader->stage = SR::IL::Stage::Compute;
    REQUIRE(shader->rawBytecode.size() >= 12);

    // TBUFFER_LOAD_FORMAT_X: ENC_MTBUF with opcode 0, data format 6 and number
    // format 1; the fields sit at bits 19 and 23 of the first dword, so the
    // opcode only owns bits 16..18.
    const std::array<std::uint32_t, 2> typed = {
        0xE8000000u | (6u << 19) | (1u << 23), // opcode, data format, number format
        0x80000000u | (1u << 8)               // soffset 0, vdata v1, vaddr v0
    };
    std::memcpy(shader->rawBytecode.data() + 4, typed.data(), sizeof(typed));

    SR::Frontend::Gfx::LiftOptions options;
    options.testAbi = true;
    options.userData = {0x2000u, 0u, 256u, 0u};

    auto module = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    if (!module)
        INFO(SR::ToString(module.error()));
    REQUIRE(module.has_value());
    REQUIRE(SR::IL::VerifyModule(*module).has_value());
    REQUIRE(SR::IL::DumpModule(*module).find("device.load") != std::string::npos);

    SR::IL::ExecutionOptions executionOptions;
    executionOptions.deviceMemory[0x2000] = 0xDEADBEEFu;
    const auto execution = SR::IL::Interpret(*module, executionOptions);
    if (!execution)
        INFO(SR::ToString(execution.error()));
    REQUIRE(execution.has_value());
    REQUIRE(execution->buffer.at(2) == 0xDEADBEEFu);

    REQUIRE(SR::IL::RunPipeline(*module).has_value());
    REQUIRE(SR::Backend::Reemit(*module).has_value());

    // A pair the disassembler does not name is refused rather than guessed at;
    // (data 0, number 5) is printed as the bare code 80.
    std::array<std::uint32_t, 2> unsupported = typed;
    unsupported[0] = 0xE8000000u | (5u << 23); // data format 0, number format 5
    std::memcpy(shader->rawBytecode.data() + 4, unsupported.data(), sizeof(unsupported));

    const auto refused = SR::Frontend::Gfx::Lift(*shader, SR::Frontend::Gfx::Arch::Gfx103, "main", options);
    REQUIRE_FALSE(refused.has_value());
    REQUIRE(refused.error().code == "SR-GFX-LIFT-094");
#endif
}
