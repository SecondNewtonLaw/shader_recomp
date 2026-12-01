# shader_recomp architecture (v1)

Status: final design, no implementation. The IL specification is
[IL_ARCHITECTURE.md](IL_ARCHITECTURE.md).

## 1. Design goal

Adding an ISA should mean writing an architecture definition, not a front end.

The framework provides everything that is not architecture-specific:

- container and instruction decoding driven by a schema
- basic-block construction and the CFG
- control-flow analysis (CFA): reachability, dominators, loops, irreducibility
- SSA construction from a physical register file
- the common IL, its verifier and its dump
- structurization and SPIR-V emission

An architecture module supplies data: opcode encodings, operand schemas, register
layout, lowering rules, resource and signature conventions. Small hooks exist
for irregular encodings, but a well-formed ISA should not need C++ per opcode.

## 2. Pipeline

```
                 ARCHITECTURE DEFINITION (per ISA, declarative)
                 +--------------------------------------------+
                 | decoder schema                             |
                 | register file layout                       |
                 | opcode table: encoding + lowering           |
                 | resource / signature / calling convention   |
                 +--------------------------------------------+
                                   |
 bytes                             v
   |                    +-------------------------+
   +------------------> |  Binary Reader (common) |  decode tokens/words,
                        +-------------------------+  validate container
                                   |
                                   | DecodedShader: instruction stream + labels
                                   v
                        +-------------------------+
                        |  Decode (per ISA)       |  opcode + operands
                        +-------------------------+
                                   |
                                   v
                        +-------------------------+
                        |  Translate (per ISA)    |  register-transfer IL
                        +-------------------------+
                                   |
                                   v
                        +-------------------------+
                        |  CFA (common)           |  blocks, edges, dominators,
                        |                         |  dominance frontiers, loops
                        +-------------------------+
                                   |
                                   v
                        +-------------------------+
                        |  SSA (common)           |  alloca promotion, phis,
                        |                         |  renaming
                        +-------------------------+
                                   |
                                   v
                        +-------------------------+
                        |  Optimize (common)      |  DCE, unreachable blocks,
                        |                         |  folding
                        +-------------------------+
                                   |
                                   | COMMON_SHADER::Module (typed SSA IL)
                                   v
                        +-------------------------+
                        |  Lift to SPIR-V (common)|  structure or spill,
                        |                         |  emit, validate
                        +-------------------------+
                                   |
                                   v
                              SPIR-V words
```

Per-ISA code lives in exactly two places:

1. the architecture definition consumed by the reader;
2. the lowering entries consumed by the remapper.

Both are tables. Neither contains CFG, SSA or SPIR-V logic.

## 3. The architecture definition

```cpp
namespace ShaderRecomp {

struct Architecture {
    std::string_view name;              // "dxbc", "dxil", "gcn", "sass"
    std::string_view displayName;

    DecoderSchema decoder;              // token stream or fixed-word encoding
    RegisterFileLayout registers;       // classes, widths, aliasing, initial state
    std::span<const OpcodeSpec> opcodes;
    std::span<const SignatureRule> signatures;
    std::span<const ResourceRule> resources;
    CallingConvention callingConvention;
    ControlFlowRules control;           // branch/call/return/barrier forms
    StageRules stages;                  // how the entry stage is recovered

    std::span<const ArchitectureHook> hooks; // optional, see below
};

std::span<const Architecture> AllArchitectures();

} // namespace ShaderRecomp
```

### Decoder schema

Two schemas cover most shipped formats:

- `TokenStream`: a 32-bit opcode token, optional extended tokens, then operands.
  Operand forms declare their own encoding (register token with modifiers,
  immediate, resource, label).
- `FixedWord`: fixed-width words with bitfields; instruction length is derived
  from the opcode.

Anything else (variable-length prefixes, inline literals, block payloads) is
described with operand forms rather than a new decoder. A hook is available when
a format genuinely cannot be expressed; the hook returns operands, not IL.

### Opcode specification

```cpp
struct OpcodeSpec {
    OpcodeId id;                 // allocated in the architecture's namespace
    std::string_view mnemonic;
    Encoding encoding;           // pattern, length, operand forms
    OperandSchema operands;      // kinds, widths, read/write, masks
    Lowering lowering;           // Expand template | Intrinsic | Control
    Effect effects;              // memory, barrier, wave, status, side effects
    Flags flags;                 // predicated, saturating, writes status, ...
};
```

`Lowering` is data:

- `Expand`: an ordered template of IL operations, with operand bindings. Covers
  arithmetic, bit operations, comparisons, conversions, selects and most moves.
- `Intrinsic`: a named IL intrinsic plus a result/type rule. Used when the
  operation has no direct IL equivalent.
- `Control`: branch, conditional branch, call, return, barrier, terminate. The
  remapper turns these into CFG edges and IL terminators; the descriptor only
  says which operands are targets and what condition applies.
- `Custom`: a named hook for the rare instruction whose expansion depends on
  values the template cannot express.

A table entry is small. A hypothetical fixed-word ISA:

```cpp
constexpr OpcodeSpec kAdd = {
    .id = 0x02,
    .mnemonic = "add",
    .encoding = { .pattern = 0x02, .length = Fixed32, .forms = { DestReg, SrcReg, SrcReg } },
    .operands = { .dest = WriteMask::Xyzw, .src = { ReadWhole, ReadWhole } },
    .lowering = ExpandIAdd(),
    .effects = Effect::None,
    .flags = Flag::WritesStatus,
};
```

The remapper reads `lowering`, binds the decoded operands, and emits IL. The
architecture author never writes a switch statement.

### Lowering rules

Every opcode must have one of:

- an `Expand` template that produces IL;
- an `Intrinsic` with a defined result type and semantics;
- a `Control` kind that the CFG builder understands;
- a `Custom` hook, registered by name.

A validation pass runs when an architecture is registered: every opcode has a
lowering, operand counts match, control opcodes declare targets, expansions
reference known IL opcodes. Misconfiguration is a startup error, not a runtime
surprise on a customer shader.

## 4. COMMON_SHADER: the malleable IL

The concrete model, instruction set, attributes, intrinsics and lowering stages
are specified in [IL_ARCHITECTURE.md](IL_ARCHITECTURE.md). This section is the
summary.

The IL is open for extension without editing the core.

### Form

```
Module      stage, entry, types, constants, resources, signatures, functions
Function    blocks, values, debug names, pc range
Block       instructions + exactly one terminator, predecessors/successors
Instruction opcode id, optional typed result, typed operands, source pc
Value       type, definition, uses
```

Instructions are generic containers:

```cpp
struct Instruction {
    OpcodeId op;
    TypeId type;                 // invalid for void / control ops
    SmallVector<ValueId> operands;
    SmallVector<BlockId> targets;   // for control ops
    SourceLocation source;
};
```

### Opcode registry

Opcodes are registered, not hard-coded in a global enum:

```cpp
struct OpcodeInfo {
    OpcodeId id;
    std::string_view name;       // dump name, e.g. "iadd", "wave_ballot"
    OpcodeCategory category;     // Core | Control | Intrinsic | Isa
    Arity arity;
    ResultKind result;           // None | Value | Multi
    Effect effects;
    LoweringTarget target;       // canonical IL op, or SPIR-V intrinsic
};
```

Core opcodes are a reserved range; intrinsics and ISA-local opcodes are
allocated into namespaces. Adding an operation means adding a registry entry and
an emitter mapping, not editing every switch in the codebase.

"Malleable" means three concrete things:

- an ISA opcode can be introduced as an intrinsic before it has a canonical
  lowering, then rewritten later without touching the decoder;
- IL-to-IL rewrites match on opcode ids and can replace one op with any
  sequence, including new ops;
- the dump, verifier and emitter read opcode metadata, so a new op appears in
  all three immediately.

### Types and values

- Scalars: bool, i8/i16/i32/i64, f16/f32/f64, plus vendor 8/16-bit float types
  as explicit types, not opcode variants.
- Composites: fixed vectors (any width), matrices, arrays, structs, pointers,
  images, samplers, sampled images.
- Integer signedness is explicit.
- Partial-register writes are normalized at definition: a masked write becomes
  extract/insert or a vector select producing a new SSA value. Phi nodes never
  need per-component tracking.
- Predication lowers to `select` when it only picks a value, and to control flow
  when it guards effects. Guards are eliminated before SSA.
- Execution masks never become values. They become per-invocation predicates
  and CFG edges; only wave operations return mask-typed data. Uniformity is a
  hint, not a type.

### Control flow

The IL carries a plain CFG, not structured control flow. Block, edge and
terminator rules:

- exactly one terminator per block;
- every branch target is a block;
- unreachable blocks are preserved until an explicit cleanup pass;
- loops and irreducible regions are represented structurally in the CFG and
  recovered later by the structurizer.

## 5. CFA and CFG services

Provided by the framework and used by the generic remapper:

| Service | Output |
|---|---|
| Block construction | leaders, blocks, edges from branch/call/return descriptors |
| Reachability | live blocks, dead blocks, entry closure |
| Dominators | dominator tree, immediate dominators, dominance frontiers |
| Post-dominators | post-dominator tree, join points |
| Loop analysis | natural loops, headers, latches, preheaders, exits |
| SCC / irreducibility | strongly connected components, irreducible regions |
| SSA construction | reaching definitions over the register file, phi insertion, renaming |
| Use/def chains | per-value uses, per-block defs/lives |

The remapper only orchestrates: decode, build CFG, run SSA, bind opcode
templates. Algorithms live in one place, are tested independently, and improve
every ISA at once.

## 6. ISARemapper

The remapper is common code with a per-ISA opcode table:

1. Take the instruction stream and labels from the reader.
2. Build blocks and the CFG using `ControlFlowRules`.
3. Run CFA.
4. Build SSA over `RegisterFileLayout`, honoring write masks and predication.
5. For each instruction, look up `OpcodeSpec`, bind operands, and emit the
   lowering template or intrinsic.
6. Resolve resources and signatures through the architecture rules.
7. Verify the module, then return it with diagnostics attached to source pcs.

Failure modes are diagnostics: unknown opcode, operand form not supported for
this variant, unmapped intrinsic, budget exceeded. No instruction is skipped.

## 7. ISAReemitter

Common code, no ISA knowledge:

- structurize the CFG (selection/loop merges, continue targets, phi placement);
- canonicalize IL (optional small passes: constant folding, dead code, copy
  propagation);
- allocate IDs and deduplicate types/constants deterministically;
- apply decorations, execution modes and entry-point interface;
- select capabilities/extensions from the operations actually used;
- encode through the SPIR-V writer and validate the result.

Emitter mappings are table-driven from `OpcodeInfo`. An intrinsic either binds
to a SPIR-V opcode template or has an emitter hook; both are common code keyed
by intrinsic id, never by ISA.

### DXIL emitter

The DXIL backend lowers the same IL to LLVM IR text carrying the DXIL metadata a
compute shader needs, so it can be assembled with `llvm-as` and wrapped in a DXBC
container. It is built on a small IR wrapper in `SR.Backend/DXIL/IR.hpp`, because
LLVM IR states the type of every use and the wrapper is where those types live:

```cpp
auto* function = program.AddFunction();
function->instructions.push_back(DXIL::Instructions::Create(DXIL::InstructionId::Add, a, b));
function->instructions.push_back(DXIL::Instructions::Compare(DXIL::InstructionId::ICmp, "ult", a, b));
function->instructions.push_back(DXIL::Instructions::Call("dx.op.threadId.i32", DXIL::TypeId::I32, 1u, 0u));
```

An instruction is a handle to shared data, so pushing it into a block keeps any
operand that already names it valid; the printer assigns ids in emission order and
emits the `dx.op` declarations and `!dx.*` metadata.

The lowering (`SR.Backend/DXIL/Lower.cpp`) consumes the **lift form**, not SSA:
allocas, loads and stores become `alloca`/`load`/`store`, which LLVM IR accepts
without an SSA pass. Two conversions come from the lift form's own choices: a mask
lives in a u32 slot, so a mask load compares the word with zero and a mask store
widens it, and a branch condition is compared with zero when it is not already i1.

`--dxil <out.ll>` writes the text. What the backend refuses it refuses with a
diagnostic naming the IL operation: resources, image access, atomics, calls and the
unmodelled intrinsics are not lowered yet, and the stage is compute only. The
intrinsic refusal names the intrinsic, which is what turns the corpus wall into a
list: over the 91 `gfx1030` fixtures, `--dxbc` produces a container for 3, and the
main body of refusals is the descriptor heap the lifter still refuses (29 + 11),
then `test.buffer-store` (13) and `local.store` (11) - a UAV and groupshared
access - and the unary math forms (7). The
checked-in test builds a program through the wrapper, lowers `gfx1030/loop`, and
asserts the entry point, the `dx.op` declaration and the metadata; the emitted text
for that fixture assembles with `llvm-as` (exit 0) and round-trips through
`llvm-dis`.

#### The container

`LowerToContainer(module, options)` returns the blob D3D12 takes as
`D3D12_SHADER_BYTECODE`; `--dxbc <out.dxil>` writes the same bytes. The container is
`DxilContainerHeader` (fourcc `DXBC`, a 16-byte digest, version 1.0, size, part
table) followed by the parts dxc writes, in its order - `SFI0`, `ISG1`, `OSG1`,
`PSV0`, `DXIL` - where the `DXIL` part holds a `DxilProgramHeader` and the bitcode:

| Field | Value |
|---|---|
| `ProgramVersion` | `(shaderKind << 16) \| (major << 4) \| minor`, compute 6.0 is `0x00050060` |
| `SizeInUint32` | the program header plus the padded bitcode, in words |
| `DxilMagic` | `DXIL` |
| `DxilVersion` | `0x100` for 6.0 through `0x108` for 6.8 |
| `BitcodeOffset` | 16, the size of `DxilBitcodeHeader`, so the bitcode starts at part + 32 |

The bitcode is written in process by `SR.Backend/DXIL/Bitcode.cpp`, in the dialect a
DXIL container carries: LLVM 3.7's, with module version 1 (relative value ids), the
type block and typed pointers. Nothing shells out to `dxc` or `llvm-as`. Every
record is an `UNABBREV_RECORD`, so no abbreviation table has to be reproduced. The
module declares the triple `dxil-ms-dx` and the metadata the validator checks:
`dx.version`, `dx.valver`, `dx.shaderModel`, and `dx.entryPoints` as
`!{void ()* @entry, !"entry", null, null, !{i32 4, numthreads}}`. A `dx.op` call
states its opcode as the first argument, and the validator reads the number rather
than the callee's name: `threadId` is 93.

Three of these were established by measurement, not by reading a specification:

- **The triple.** `dxil.dll` answers "Unknown target triple
  'dxil-pc-shadermodel6.0-compute'" for the form the LLVM directx target emits, so
  the module declares `dxil-ms-dx`, which is what dxc writes too.
- **The validator version picks the `PSV0` shape.** The validator refuses a
  container whose `PSV0` disagrees with the module: `dx.valver` 1.0 expects the
  24-byte record, 1.4 through 1.9 the 36-byte one, and 1.10 the 56-byte one that
  carries the thread group size and the entry name. The emitter declares 1.9 and
  writes the 36-byte record, because 1.9 is the newest validator in circulation
  here; a module declaring 1.10 is refused by it, as dxc's own output is.
- **The header digest is a signature, not a checksum.** D3D12 refuses a container
  whose digest is zero ("unsigned") and one whose digest does not match
  ("corrupt"), and no MD5 of any range of the container reproduces it. `dxc -Vd`,
  which skips validation, leaves the field zero, and running a container through
  the validator fills it in. So `SignContainer` (and `--sign`) loads `dxil.dll` and
  calls its validator in process - no compiler and no spawned process - and
  returns the signed bytes; a refusal comes back as `SR-DXIL-031` carrying the
  validator's own message.

What the container does not carry yet is the rest of the reflection data: `STAT`
and the shader hash part. `PSV0` states the stage and the signature counts; the
thread group size and the entry name live in `!dx.entryPoints`, which is where the
module states them for this record revision.

Verified end to end on the software adapter: `dxil.dll` validates the container
with no diagnostics, and `D3D12CreateComputePipelineState` on WARP loads the signed
blob (`hr=0`). The unsigned container is refused, which is what the signature is
for. The shader is not executed - only the pipeline state is created.

The tests assert the container fields, the exact `PSV0` record, read the blob back
through `DxbcContainer::Parse` and `DxilReader`, and check that 6.6 maps to
`0x00050066` and `0x106` while 69 is refused. Signing is exercised when `dxil.dll`
is beside the test binary and skipped with `SR-DXIL-030` when it is not.

#### Retargeting a console container

`RetargetContainer(source, options)` takes an existing DXIL container instead of a
module: it finds the part whose program header addresses an LLVM bitstream (the
`DXIL` part when the payload is one, `STAT` when it is not), copies the bitcode with
the target triple rewritten to `dxil-ms-dx` and the named metadata DXIL does not
define dropped, rebuilds a PC container from the source's reflection parts, and
signs it. `--retarget <out.dxil> <in.bin>` does the same from the command line.

The copy is a bitstream pass, not a module reader: `SR.Backend/DXIL/Transcode.cpp`
reads blocks and records - including abbreviated records and the block-info table
that defines them - and writes them back as plain records, so every type, constant,
instruction and `dx.*` metadata node survives untouched. Nothing in it interprets a
type or an instruction, which is the point: a construct DXIL forbids is not silently
dropped by a rewriter that does not understand it.

The retail console compute shader in the corpus is the measurement. Before the
retarget the validator reports, in this order, `Unknown target triple
'dxil-ms-xb2'` and `Named metadata 'xbox.compiler.options' is unknown`. After it,
both are gone and what remains is IR-level:

| Refusal | What it means |
|---|---|
| `Instructions must be of an allowed type`, at `insertvalue { i32, i32, i32, i32 }` | DXIL forbids aggregate instructions; the console compiler built struct values inline |
| `External function 'xbox.global_store_dword_with_cache' is not a DXIL function` | the module calls console-only intrinsics |

So a container rewrite carries a console shader only when its IR is already standard
DXIL. When it is not, the refusal names the instructions and the functions, and
`SR-DXIL-031` carries the validator's full message rather than a summary. The
`dxil-ms-xb2` module is therefore read and retargeted as far as a container can be,
and the remaining work is IR rebuilding, not container plumbing.

The two constructs are not equally tractable. The parser (`Parse.hpp`) reads the
module into functions and instructions, and by name it finds the console calls:
`xbox.global_store_dwordx4_with_cache` and `xbox.global_store_dword_with_cache`, both
of which take an `i64` **raw GPU virtual address** read out of the resource through
`dx.op.rawBufferLoad`. `dx.op.rawBufferStore` takes a handle, and no handle can be
synthesised from a virtual address, so rewriting the store would emit wrong code.
`RetargetContainer` therefore refuses it before it signs, with its own code:

```
SR-DXIL-032 console global store needs a VA binding map: the module calls
'xbox.global_store_dwordx4_with_cache', whose i64 operand is a raw GPU virtual
address read through the resource handle, and no dx.op store can address one
```

That fires without `dxil.dll`, so a caller can branch on it before deciding whether
to supply a VA-to-handle table (a bindless heap with `createHandleFromHeap`) or to
target physical storage buffers. The aggregates are the other construct - 13
`insertvalue` sites forming four chains - and every one of those chains terminates
in one of those two refused calls, so with the store refused there is no aggregate
left to scalarise; a pass that did it today would have no reachable input. A module
whose aggregates feed something allowed will still be refused by `SR-DXIL-031`
naming `insertvalue`, and that is the fixture a scalariser would be written against.

The transcoder is also checked against a module it did not write: dxc's own
container, whose records are all abbreviated, retargets and reaches the validator's
metadata load, which then refuses it for its declared validator version (`1.10`
against a `1.9` validator) - proof that the types, constants, functions and metadata
were copied faithfully, since the validator had to read them to say so.

#### Reading a console DXIL container

The same program header also appears in a console container, where the `DXIL` part
holds an XDAT metadata block and the program is repeated in `STAT`. That container
is still DXIL, not the machine-code container `XboxShaderContainer` reads, and the
two are told apart by what the program header addresses: an LLVM bitstream
(`BC C0 DE`) or a `NOBC` stub with the code in XDAT. `DxilProgram::HasBitcode`
answers that, `XboxShaderContainer::Probe` declines a part that answers yes, and
`DxilReader` takes the `DXIL` part, falling back to `STAT` only when the `DXIL`
part has no bitstream. Both copies exist in the retail fixture and they are not
equivalent - the `DXIL` copy is the module with the entry point's body, the `STAT`
copy is declaration-only - so the part that is read is asserted, not assumed.

## 8. Target graph

Current backbone:

```
SR.Common        IL, diagnostics, byte reader, verifier, dump, CFA/SSA helpers
SR.Frontend      generic reader + remapper, frontend interfaces
SR.Backend       structurizer + SPIR-V emitter + validation
SR.CLI           driver
SR.Tests         Catch2
SR.Fuzzing       optional reader/parser fuzzing harness (BUILD_FUZZING)
```

Per-ISA modules land as `SR.Arch.*` targets when their opcode tables are added:

```
SR.Arch.DXBC     decoder schema, opcode table, lowering rules
SR.Arch.DXIL     decoder schema, opcode table, lowering rules
SR.Arch.GCN      decoder schema, opcode table, lowering rules
SR.Arch.SASS     decoder schema, opcode table, lowering rules
```

Dependencies:

```
SR.Frontend  -> SR.Common
SR.Backend   -> SR.Common, SPIRV-Tools
SR.Arch.*    -> SR.Common (opcode ids, lowering templates)
SR.CLI       -> SR.Frontend, SR.Backend, every SR.Arch.*
SR.Tests     -> all of the above
SR.Fuzzing   -> SR.Frontend
```

Adding an ISA is one `SR.Arch.*` directory and one entry in the CLI's
architecture table. Nothing in `SR.Frontend`, `SR.Backend` or the IL changes.

## 9. Error handling and limits

- Malformed input, unsupported opcodes and unsupported intrinsics return
  `std::expected<T, Diagnostic>`.
- Internal invariant violations assert. A malformed module produced by the
  remapper is a bug, not an input error.
- Diagnostics carry a container offset or instruction pc and a stable code.
- Readers, CFA and the remapper enforce budgets: container size, instruction
  count, block count, value count, phi count, nesting depth.
- Endianness is resolved in the reader; IL values are host typed.
- Determinism: no unordered iteration in observable paths; resources sorted by
  binding; ids allocated in walk order. Same input, same bytes out.

## 10. Testing

| Layer | Evidence |
|---|---|
| Architecture definition | registration validates every opcode, operand schema and lowering |
| Binary Reader | real containers decode with expected metadata; hostile inputs rejected at the right offset |
| CFA | dominators, loops and SSA invariants tested on constructed CFGs with known answers |
| ISARemapper | golden IL dumps per ISA; verifier success; one test per lowering rule family |
| ISAReemitter | constructed modules emit and pass validation; golden disassembly |
| End to end | container -> SPIR-V -> validation; each failure has a precise diagnostic |

Every stage has a stable textual dump. Regression diffs are read per layer, and
a new ISA reuses the same dumping and comparison infrastructure.

## 11. Resolved decisions

1. **Descriptor form.** C++ `constexpr` tables. AMD tables are generated from
   the machine-readable XML, NVIDIA tables are hand-written from the published
   opcode list, Intel tables are generated from vISA/IGC.
2. **Hook budget.** Named hooks only for irregular encodings or lowering. No
   hook may build CFG, SSA or SPIR-V.
3. **Lowering coverage.** A core operation when the IL expresses the semantics
   directly; an intrinsic with a payload otherwise.
4. **Canonical op set.** The core set frozen in [IL_ARCHITECTURE.md](IL_ARCHITECTURE.md):
   unary/binary/ternary arithmetic, compare, select, convert, bitcast,
   extract/insert, shuffle, alloca, load/store/atomic, phi, call, kill,
   intrinsic and terminators. New behaviour goes through intrinsics, not new
   core concepts.
5. **Structurization.** Common emitter. Per-ISA convergence hints are optional
   annotations; irreducible and indirect-flow cases use dispatch flattening.
6. **Partial writes.** Whole-value SSA with `Bitcast`/`Insert` at the
   definition. No component-tracked phis.
7. **First architecture.** DXBC SM5, then DXIL. AMD GCN/RDNA and NVIDIA SASS
   follow the same architecture-definition interface.
8. **SPIR-V baseline.** SPIR-V 1.6, Vulkan 1.3. Capabilities are enabled on
   demand; a missing capability is a diagnostic, never a downgrade.
