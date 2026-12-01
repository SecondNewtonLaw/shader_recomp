#pragma once

#include <cstdint>
#include <string_view>
#include <variant>

#include "SR/Common/IL/Attributes.hpp"
#include "SR/Common/IL/Signature.hpp"
#include "SR/Common/IL/Types.hpp"

namespace SR::IL {

enum class IntrinsicId : std::uint16_t
{
    None = 0,
    WaveBallot,
    WaveVote,
    WaveShuffle,
    WavePermute,
    WaveMatch,
    WaveReduce,
    WavePrefix,
    WaveLeader,
    WaveBroadcastFirst,
    WaveActiveMask,
    MaskBit,
    WaveLaneId,
    Derivative,
    Quad,
    TextureSample,
    TextureStore,
    ImageAtomic,
    Mma,
    TensorLoad,
    TensorStore,
    RayQuery,
    Send,
    SpecialReg,
    Transcendental,
    Division,
    DotProduct,
    Sad,
    Average,
    Bitfield,
    BytePermute,
    StochasticRound,
    Compress,
    Decompress,
    Barrier,
    Fence,
    AsyncCopy,
    AsyncWait,
    ResourceFromValue,
    Clock,
    SetMeshOutputs,
    MeshVertexPosition,
    // A per-vertex output at a location: index, location and four components.
    MeshVertexAttribute,
    MeshPrimitiveVertices,
    Sleep,
    Yield,
    DebugBreak,
    Trap,
    TestBufferStore,
    TestBufferLoad,
    LocalStore,
    LocalLoad,
    StageInput,
    StageOutput,
    UserData,
    DeviceLoad,
    DeviceStore,
    DeviceAtomic,
    ImageLoad,
    ImageStore,
    ImageSample,
    // Image queries and atomics: the desc names the surface and the component,
    // the atomic kind lives with it.
    ImageQuerySize,
    ImageQueryLod,
    ImageGather,
    EmitVertex,
    EndPrimitive,
    // Per-invocation staging for a geometry stage that publishes vertices by
    // message rather than by export: the shader writes a slot's components and
    // then emits the slot.
    GeometryStageStore,
    GeometryStageLoad,
    // One past the last id, so the verifier does not name an id in its bound.
    Count,
};

enum class SpecialRegId : std::uint16_t
{
    ThreadIdX,
    ThreadIdY,
    ThreadIdZ,
    WorkgroupId,
    WorkgroupSize,
    LocalInvocationId,
    GlobalInvocationId,
    GlobalOffset,
    NumWorkgroups,
    SubgroupLocalInvocationId,
    SubgroupSize,
    NumSubgroups,
    SubgroupId,
    Clock,
    FlatScratchBase,
    PrivateBase,
    SharedBase,
    DispatchPtr,
    QueuePtr,
    KernargPtr,
    ExecMaskLow,
    ExecMaskHigh,
};

enum class MathFn : std::uint8_t
{
    Rcp,
    Rsq,
    Exp,
    Exp2,
    Log,
    Log2,
    Sin,
    Cos,
    Tanh,
    Atan2,
    Sqrt,
};

enum class VoteMode : std::uint8_t
{
    Any,
    All,
    Uniform,
};

enum class ShuffleMode : std::uint8_t
{
    Index,
    Up,
    Down,
    Xor,
    Butterfly,
};

enum class DerivativeMode : std::uint8_t
{
    Ddx,
    Ddy,
    DdxFine,
    DdyFine,
    DdxCoarse,
    DdyCoarse,
    Fwidth,
    FwidthFine,
    FwidthCoarse,
};

enum class ReduceOp : std::uint8_t
{
    Add,
    Mul,
    Min,
    Max,
    And,
    Or,
    Xor,
};

struct SpecialRegPayload
{
    SpecialRegId id = SpecialRegId::ThreadIdX;
};

struct VotePayload
{
    VoteMode mode = VoteMode::Any;
};

struct ShufflePayload
{
    ShuffleMode mode = ShuffleMode::Index;
    std::uint32_t width = 0; // 0 = natural subgroup width
};

// A buffer atomic on a device address. The operation and width are data, so a
// new opcode maps onto this instead of onto emitter code.
enum class DeviceAtomicKind : std::uint8_t
{
    Add,
    Sub,
    MinU,
    MinI,
    MaxU,
    MaxI,
    // A float operation: the value and the result are 32-bit float bits, so an
    // emitter can pick the float atomic instead of the integer one.
    MinFloat,
    MaxFloat,
    And,
    Or,
    Xor,
    Exchange,
    CompareExchange,
    Increment,
    Decrement,
};

struct DeviceAtomicDesc
{
    DeviceAtomicKind kind = DeviceAtomicKind::Add;
    std::uint8_t bits = 32; // 32 or 64
    // A compare-exchange takes the compare value as a third operand; VDATA and
    // the register above it hold the two inputs.
    bool hasComparator = false;
};

struct BarrierPayload
{
    MemoryScope scope = MemoryScope::Workgroup;
    MemoryOrder order = MemoryOrder::Release;
    std::uint32_t count = 0; // 0 = all invocations
};

struct FencePayload
{
    MemoryScope scope = MemoryScope::Device;
    MemoryOrder order = MemoryOrder::Release;
};

struct SampleDesc
{
    std::uint8_t dimensions = 2;
    bool arrayed = false;
    bool shadow = false;
    bool gather = false;
    bool implicitLod = false;
    std::uint8_t components = 4;
};

struct DotDesc
{
    std::uint8_t inputBits = 8;
    std::uint8_t elements = 4;
    bool accumulate = false;
    bool signedInput = true;
};

struct SendDesc
{
    std::uint32_t message = 0;
    bool known = false;
};

// Which read-modify-write an image atomic performs.
enum class AtomicKind : std::uint8_t
{
    Add,
    Sub,
    SMin,
    UMin,
    SMax,
    UMax,
    And,
    Or,
    Xor,
    Exchange,
    CompareExchange,
    Increment,
    Decrement,
    // Float min/max: SPIR-V spells them with SPV_EXT_shader_atomic_float_min_max,
    // so they are their own kinds rather than an integer compare.
    FMin,
    FMax,
};

struct TestBufferDesc
{
    std::uint32_t set = 0;
    std::uint32_t binding = 0;
};

// One dword of the user data block the dispatch or draw supplies.
struct UserDataDesc
{
    std::uint32_t index = 0;
};

// One component of an image texel. The source names the surface through a T#
// descriptor; the host binds the image the descriptor resolved to, so the
// access carries the binding and the component index.
struct ImageAccessDesc
{
    std::uint32_t set = 0;
    std::uint32_t binding = 0;
    std::uint32_t samplerBinding = 0;
    std::uint8_t component = 0;
    std::uint8_t dimensions = 2;
    // A sampled image is read through a sampler (normalized float coordinates);
    // a storage image is read at integer texel coordinates.
    bool sampled = false;
    // SPIR-V image format (0 = unknown). An atomic needs an integer format.
    std::uint8_t format = 0;
    // The gathered channel of a gather4; `component` selects the texel.
    std::uint8_t channel = 0;
    // How a sampled read uses its extra operands: 0 reads level zero, 1 takes an
    // explicit level, 2 takes a gradient pair (four operands) and 3 takes a bias.
    std::uint8_t sampleMode = 0;
    // The constant (x, y) texel offset of the _o forms. SPIR-V states a
    // const-offset as constant data, so a computed offset is refused rather than
    // folded into the coordinates.
    bool hasOffset = false;
    std::int8_t offsetX = 0;
    std::int8_t offsetY = 0;
    // A multisampled storage read: `component` selects the sample and SPIR-V
    // reads it through OpImageRead's Sample operand.
    bool multisampled = false;
    // The read-modify-write, when the access is an atomic.
    bool atomic = false;
    AtomicKind atomicKind = AtomicKind::Add;
};

using Payload = std::variant<std::monostate,
                             SpecialRegPayload,
                             VotePayload,
                             ShufflePayload,
                             BarrierPayload,
                             DeviceAtomicDesc,
                             FencePayload,
                             SampleDesc,
                             DotDesc,
                             SendDesc,
                             TestBufferDesc,
                             StageIoDesc,
                             UserDataDesc,
                             ImageAccessDesc>;

struct IntrinsicSpec
{
    IntrinsicId id = IntrinsicId::None;
    std::string_view name;
    std::uint8_t minOperands = 0;
    std::uint8_t maxOperands = 0;
    std::uint8_t minResults = 0;
    std::uint8_t maxResults = 0;
    Effect effects = Effect::None;
    bool requiresUniformControlFlow = false;
};

[[nodiscard]] const IntrinsicSpec& GetIntrinsicSpec(IntrinsicId id) noexcept;
[[nodiscard]] std::string_view ToString(IntrinsicId id) noexcept;
[[nodiscard]] std::string_view ToString(SpecialRegId id) noexcept;
[[nodiscard]] std::string_view ToString(MathFn fn) noexcept;

} // namespace SR::IL
