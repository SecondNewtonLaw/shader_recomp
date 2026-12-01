# Xbox Series X|S GPU to SPIR-V

Status: phases 1-5 landed and verified on hardware; phase 6 (merged stages) is
landed for the legacy ES/GS export path and open for NGG; phase 7 (title sweep)
waits on real shader packs. This document records what a console
shader actually is on the wire, what the translation contract with the rest of
the pipeline is, and the order in which the missing pieces are built. Numbers
and layouts are taken from three independent reverse-engineering efforts, and
anything that only one of them reports is marked as unconfirmed.

## 1. What the hardware is

| | Xbox Series X | Xbox Series S |
|---|---|---|
| SoC codename | Arden | Sparkman |
| GPU | 52 CU RDNA2, 3.6 GHz | 20 CU RDNA2, 1.565 GHz |
| API | D3D12.X only (no D3D11.X) | same |

The ISA lineage is GFX10, not GFX11 or GFX12: the console toolchain emits
GFX10.3-class encodings (`ENC_VINTRP`, `ENC_EXP`, `ENC_MIMG` and the MUBUF /
MTBUF / DS families are all the RDNA1/2 forms we already decode a part of).
Wavefronts are 64 lanes by default with a per-program wave32 opt-in, unlike the
RDNA4 hardware this repository is currently verified on.

D3D12.X names resources through console descriptors (T# for textures, V# for
buffers, S# for samplers) that live in shader-visible heaps, and passes root
signature state to the shader as *user SGPRs*. A console shader therefore knows
its resources through scalar registers, not through a host API binding table.

## 2. Shader delivery

A shipped shader is a DXBC container whose program part carries **machine code
instead of LLVM bitcode**. The PC-side parts (`SFI0`, `ISG1`, `OSG1`, `PSG1`,
`PSV0`, `HASH`) are still present and still describe the input/output
signatures, so they remain the authority on attribute rows.

Two payloads have been observed behind that program header, and they are told
apart by what the header addresses:

| Payload | Program part | What the header points at |
|---|---|---|
| machine code | `DXIL` | a four-byte `NOBC` stub; the code is in XDAT as XBCH -> FSSM |
| DXIL | `DXIL` | an LLVM bitstream (`BC C0 DE`); XDAT only carries metadata |

The second shape is a console container that still ships LLVM bitcode - the
retail title's first compute PSO is one (`dxil-ms-xb2`, 6.5, 5136 bytes). It
repeats the program in `STAT`, but the two copies are not equivalent: the `DXIL`
part's copy is the module with `define void @main()`, and the `STAT` copy is a
declaration-only module carrying `!dx.resources`, `!dx.typeAnnotations` and
`!dx.counters`. The program with the entry point's body is the one to lift.

`SR.Frontend::DxilProgram::HasBitcode` is the discriminator: a part whose payload
is not a bitstream is not a DXIL program, so `XboxShaderContainer::Probe` declines
it and `DxilReader` takes the program from the `DXIL` part, falling back to `STAT`
only when the `DXIL` part has no bitstream of its own.

```
DXBC container
  part "DXIL"          DxilProgramHeader (24 B), then:
    +0x18  "XDAT"      u32 entry count, u32 table offset
                       table: count x { u32 id, u32 offset, u32 size }
                       entry offsets are relative to the part data or to
                       XDAT; both encodings have been observed, so both are
                       validated before either is used
      id 0x12          16-byte shader hash
      id 0x0d          "XBCH" header + zlib stream
      id 0x07          nested DxilProgramHeader (bitcode is a "NOBC" stub)
      id 0x0a          "xbop" compiler options
    ...                bitcode offset/size point at a 4-byte "NOBC"
  part "HASH"          container hash

XBCH
  +0x00  "XBCH"        u32 version (3)
  +0x08  packed size   u32 (XCL, DedSec) or u64 (VIctory)
  +0x10  raw size      u32 or u64 - resolved by comparing against the
                       decompressed length; a mismatch is reported, not hidden
  +0x18  zlib stream   -> FSSM

FSSM
  +0x00  "FSSM"        u32 version (0x101), u64 payload size, payload
```

The `FSSM` payload is one or more *records*, one per hardware-stage variant.
A vertex shader that also feeds a geometry shader ships two (ES and VS); a mesh
program ships one NGG source record.

```
payload +0x00  u64 graphics slot count (6)
payload +0x08  u64 record offsets: LS, HS, ES, GS, VS, PS
payload +0x48  u64 record offset: mesh (NGG)
payload +0x60  u64 record offset: compute
               absent records are 0xDEADBEEFDEADBEEF

record +0x00  u64 code offset (payload-relative)
record +0x08  u64 code size
record +0x14  u32 flags, bit 5: wave32 (clear: wave64)
record +0x28  u64 root layout table (payload-relative)
record +0x30  u64 used-resource table (payload-relative)
record +0x38  u32 root layout count
record +0x3c  u32 used-resource count
record +0x4c  u32 LDS bytes
record +0x50  u32 bits 0-9 VGPRs used, bits 20-27 SGPRs used
record +0x54  stage data (see below)
```

Root layout entries are 20 bytes: root type, table offset in dwords, user SGPR
count, base register, first user-data dword, root slot. Used-resource entries
are 20 bytes: resource type, root type, table offset in dwords, lower bound,
stride, descriptor dwords, first user-data dword, root slot. Together they are
the console's root signature: they say which user SGPR holds which root
parameter and which heap slot a descriptor table starts at.

Stage data, offsets from the end of the record (`E = record + 0x54`):

| Stage | Fields |
|---|---|
| CS | `E+0x24` `COMPUTE_PGM_RSRC2`, `E+0x28` thread-group size x/y/z |
| PS | `E+0x24` 32 inputs of 8 B (usage, row, channel mask, interp attribute, default, packed pair row, parameter slot, flags), `E+0x124` count, `E+0x134` `SPI_PS_INPUT_ADDR`, `E+0x138` `DB_SHADER_CONTROL`, `E+0x148` export-patch size and per-MRT patches |
| VS | `E+0x24` 32 inputs of 5 B (usage, row, channel mask, VGPR of channel 0, highest channel), `E+0xc4` count; `E+0xc8` 32 outputs of 6 B (usage, row, `exp param<n>`, row, slot, flags), `E+0x188` count |
| MS | outputs as VS at `E+0xc8`; `E+0x18c` `SPI_VS_OUT_CONFIG`, position format, clip/cull control, streamout, GS rsrc2, output primitive type, instance count, index format; `E+0x448` lanes per group, max vertices, max primitives, user SGPRs, topology; code starts at `E+0x45c` |

The `PS` input table is the PS equivalent of a fetch shader: it says which
`SPI_PS_INPUT_ADDR` bit and which interpolation parameter carries which
signature row. Without it, `v_interp_p1/p2` cannot be named.

### Layout uncertainty

Two published descriptions disagree on where the code pointer sits. VIctory
reads it through the record table above. XCL and DedSec read `FSSM+0xC0`
(offset, relative to `+0x10`) and `FSSM+0xC8` (size), with hardware-stage
descriptors as `u64 0x000000C0_0002_AAHH` at `+0x100`, stride `0x88`. The two
are consistent if the compute record happens to start at `payload+0xB0`; since
the record offset is data, that is plausible but not proven. The reader
therefore validates the record table first and falls back to the direct
pointer, and reports which one matched. A container where neither validates is
a diagnostic, never a guess.

## 3. Execution model

- **Waves.** One console wave is 64 lanes unless the record's wave32 flag is
  set. Cross-lane operations (`v_readlane`, `v_readfirstlane`, DPP, `ds_bpermute`,
  `v_mbcnt`, ballots) are defined over that width.
- **EXEC.** Scalar branches (`s_cbranch_scc*`, `s_cbranch_execz`, `s_cbranch_vccz`)
  are uniform per wave; vector instructions are masked by EXEC, updated by the
  `s_*_saveexec*` family, `v_cmpx_*` and `s_andn1_wrexec`/`s_andn2_wrexec`.
- **Stages.** Export (`exp`) ends a vertex/pixel program; `s_sendmsg
  GS_ALLOC_REQ` starts an NGG wave. A compute program ends with `s_endpgm`
  read from `COMPUTE_PGM_RSRC2`-controlled state.
- **User data.** Scalar registers after the user SGPR base carry root
  constants, descriptor-table pointers and root descriptor addresses in root
  order.

For SPIR-V this means `SubgroupSize` 64 (or an explicit two-half emulation
where the device cannot run 64-lane subgroups), `OpGroupNonUniformBallot`,
`OpGroupNonUniformShuffle`/`BroadcastFirst`, and per-lane predicates instead of
a register-wide EXEC.

## 4. Resources

A T#/V#/S# is 4 or 8 raw dwords. Decoding them at translation time is what makes
a static binding possible: formats, dimensions, compare/gather filters become
part of the emitted image type and sampler state. When a descriptor is only
known at dispatch, the shader must index a heap instead.

Mapping chosen for this project (the backend's `TargetProfile` already carries
`physicalStorageBuffer`):

| Console | SPIR-V |
|---|---|
| root constants, user SGPRs | push constant block, in root order |
| root descriptor (V#/T#/S# by value) | storage buffer / sampled image bound by address, or a 32-bit BDA in the push block |
| descriptor table | SSBO of raw descriptors indexed by (table offset + slot), decoded in the shader |
| directly indexed heap | SSBO of raw descriptors, heap start in a push constant |
| `ds_*` | `OpVariable` in Workgroup storage |
| LDS size | `OpEntryPoint` workgroup array sized from the record |

Descriptor-as-bytes keeps one code path for static and dynamic cases; the
specialisation that turns a raw descriptor into a typed image is an
optimisation, not the contract.

## 5. Where this repository stands

| Area | Today | Needed for Series X|S |
|---|---|---|
| Container | PC DXBC (`SHDR`/`SHEX`), DXIL bitcode, SPIR-V, cubin, HSACO, Series X|S XDAT/XBCH/FSSM (`XboxShaderContainer`) | DXBC signature parts, root layout and used-resource tables |
| ISA decode | gfx10 base table; gfx1013 and gfx103 inherit it with **no delta**; RDNA3/4 have their own tables. The whole `MIMG` table is decoded except the two BVH intersection forms, whose operand set is not MIMG-shaped | the two `MIMG` BVH forms, the `MTBUF` d16 formats between them, and the RDNA3/4 deltas |
| ISA lift | ALU, compare, conversion, branch, scalar, buffer/global/flat/scratch memory, `v_interp_p1/p2/mov`, `exp` (including `exp prim`), wave ballots, image load/store/sample through T#/S#, typed buffers for raw 32-bit formats | converting typed-buffer formats, NGG, matrices |
| Stages | `GLCompute`, `Vertex`, `Fragment` and legacy `Geometry` with IO variables, interpolation decorations, exports and vertex emission; multi-block functions still use the dispatcher fallback when the CFG is not reducible | NGG mesh, tessellation |
| Waves | thread ids as `LocalInvocationId`, compare masks as `OpGroupNonUniformBallot` (wave32 or wave64 masks), `v_readfirstlane` as `OpGroupNonUniformBroadcastFirst`, one-lane interpreter model | per-lane EXEC predication of stores, `v_readlane`/`v_writelane`, `ds_swizzle`, quad ops |
| Resources | one test buffer at set 0 binding 0 (`--test-abi`); T#/S# resolved to image and sampler bindings; image load/store/sample, size query, gather4, the coarse-derivative samples as gradient samples, the integer atomics (format stated by the pipeline, device-verified), an explicit level for `image_sample_l`/`image_sample_lz` the bias of `image_sample_b` the comparison of `image_sample_c`/`_c_l`/`_c_d`/`_c_cd`, the `_g16` packed gradient pair and the float min/max atomics, proved against a two-level image, a two-level depth surface and an R32_SFLOAT storage surface; the flat/global/scratch family is table-dispatched and covers every width the ISA defines (byte, short, dword, x2, x3, x4, d16) | T#/V#/S# decode, SRT/heap access, push constants, `get_lod` (needs a derivative group), descriptor formats |
| Verification | the software device only. `tests/pack.ps1` translates a retail title pack and groups what stops by diagnostic; `tests/sweep.ps1` translates the corpus and sets the SwiftShader manifest; `tests/software.ps1` executes 76 of the modules there with 0 failures and skips 39 whose constructs that device does not implement (the skip is decided by reading the module, because the device aborts the whole process rather than refusing an instruction); `tests/validated.ps1` runs a fixture with core, synchronization and best-practice validation and fails on any `Validation Error`; `tests/images.ps1` checks the level, bias, comparison, gradient and coarse-derivative samples against a two-level image and a two-level depth surface; `tests/graphics.ps1` draws the vertex and fragment pair on the software device and requires the pixel at the centre to be the colour the two stages computed (2080 pixels, 255 0 0 255), and draws a fragment stage that samples a two-level image with a bias and exports whether the biased sample reached level 1 (red at the centre); `tests/dataflow.ps1` compares the words each data-flow fixture stores against the buffer the IL interpreter computes for the same module, so the oracle cannot drift from the model - buffernarrow, bufferwide, typedmubuf, typedbufd16, typedbufd16hi, tbufferstore and userdatavalues all agree; `tests/flow.ps1` runs shaders whose control flow is the point - two counted loops with both branch directions, and a nested loop followed by a loop whose exit test sits in the middle - and compares the words they store against the values their source computes (1003/106 and 20/6/4); `tests/atomics.ps1` covers the buffer atomics on the buffer the dispatch addresses. The tools refuse to create a device on a vendor GPU: a hung AMD driver took the desktop down while these probes ran, so `SR.ISAProbe` and the driver-ISA round trip no longer run at all | title shader pack sweep |

## 6. Roadmap

Each phase ends with something executable, not with a table entry.

1. **Container (landed).** Read a Series X shader container down to the stage's
   code and metadata; feed the code to the existing GFX10 pipeline. Acceptance:
   the same machine code delivered as HSACO and as a console container decodes to
   the same instruction stream and emits byte-identical SPIR-V; the emitted
   module passes `spirv-val` and, when the fixture is observable, runs on the
   detected GPU with the same result. `tests/corpus/xbox/` is that fixture; the
   root layout and used-resource tables are still to be decoded.
2. **RDNA2 decode and lift (landed).** `VINTRP` and `EXP` were the two
   encodings the decoder did not know; both are decoded now (interpolation step
   in the opcode field, attribute slot and channel as fields; export target and
   enabled channels in the first dword with four source bytes in the second) and
   lifted into stage IO. A VOP3-encoded compare also names its mask destination
   in the destination field and keeps the VOPC opcode numbering, which the
   lookup and the operand decoder now honour. Acceptance: the gfx1030 vertex and
   fragment fixtures lift and emit; `tests/sweep.ps1` reports every fixture
   accepted by the driver.
3. **Graphics stages (landed).** Execution model from `Module::stage`, interface
   variables with location/builtin and interpolation decorations, vector types,
   component access chains, `OriginUpperLeft` and `DepthReplacing`. Acceptance:
   `SR.VkDraw` renders the translated pair on the RX 9060 XT (2080 of 4096
   pixels written, centre `255 0 0 255`) and prints the driver ISA of both
   stages.
4. **Waves (ballot landed).** Thread ids arrive as `LocalInvocationId`, a
   compare mask becomes `OpGroupNonUniformBallot` and the lifter writes one
   SGPR (wave32) or the pair (wave64). Acceptance: `waveballot` stores
   `popcount(ballot(tid < 1000))`, which is 64 on the RX 9060 XT in wave64 mode
   and 1 in the one-lane interpreter, from the same module. Predicating stores
   on EXEC and `v_readlane`/`v_writelane`/`ds_swizzle` remain.
5. **Resources (landed for the common cases).** User data as constants or a
   host-filled push block; V# and T#/S# resolved to buffer device addresses and
   image/sampler bindings; `image_load`, `image_store` and `image_sample`
   verified on the device, and typed buffers for the raw 32-bit formats.
   Converting formats (the data/number format table) and the tiled-surface
   decode remain; they are a format system, not an opcode gap. See section 5a
   for the plan taken from AnyPS5.
6. **Merged stages (legacy GS landed, NGG open).** A legacy geometry program is
   lifted from its exports: `exp pos0..pos3`/`exp param<n>` write the current
   vertex's outputs, the `pos0` that starts the next vertex emits the previous
   one, `exp prim` (target 20) emits the last vertex and ends the primitive, and
   `s_endpgm` flushes whatever is open. The emitter publishes plain per-vertex
   outputs with `OpEmitVertex`/`OpEndPrimitive` (geometry outputs are not
   arrays), and the execution modes carry the topologies and vertex budget,
   which arrive through `LiftOptions` because a raw code object does not state
   them. Geometry *inputs* are arrays over the primitive's vertices:
   `ds_read` on the input ring names the vertex in the address and the output
   register in the immediate, and lifts to an indexed `StageInput`, so a GS
   consumes the ES outputs through the normal Vulkan interface. Acceptance:
   `gfx1030/geometry_read` lifts, interprets against the triangle's vertices
   and draws a half-size copy (`904` of 4096 pixels, centre `255 0 0 255`) -
   the same image a vertex stage computing those positions produces without a
   geometry stage. Acceptance: `gfx1030/geometry` lifts, interprets, emits validated
   SPIR-V and draws with an empty vertex stage and the fragment fixture - 4096
   of 4096 pixels, centre `255 0 0 255` - and the driver reports the merged
   `_amdgpu_gs_main` with `s_sendmsg(MSG_GS_ALLOC_REQ)`. NGG programs, and the
   ES/GS pairing that reads the GSVS ring, remain diagnostics.
7. **Sweep (done for the corpus).** `tests/sweep.ps1` translates every
   checked-in fixture in parallel, probes each compute module with the driver's
   compiler and draws the graphics pipelines: 102 of 103 translated and accepted,
   one refused by design (the mip load), serially - eight concurrent Vulkan
   devices wedged the driver on this machine. `tools/coverage.py` derives the lifted set from
   `GfxLifter.cpp` instead of a hand-maintained list, and reports the decoded
   count beside it: gfx10 lifts 984 of its 1030 decoded opcodes (of 1149 in the
   XML), gfx1030 984 of 1030 (of 1153), gfx1200 1605 of 1721 decoded (the
   table carries aliases of instructions the XML counts once, which is why the
   the VOPC compare forms and the gfx10 renumberings of the VOP1 conversions and
   the leading-bit count). The counting itself had to be fixed before those
   numbers meant anything: a case body that only refuses used to be taken to run
   until the *next case label anywhere in the file*, and the opcode switch sits
   after the lift helpers, so a `default: return std::unexpected(...)` inside a
   helper excluded everything written until the next label - up to 1625 lines,
   across function boundaries. Eight `MTBUF` formats that `LiftMtbuf` handles and
   `v_interp_mov_f32`, which `LiftInterp` handles, were counted as unlifted
   because of it. A case body now ends at its own statement terminator, which
   moved gfx1030 from 949 to 958 of 1038 without a line of lifter changing; the
   two `_d16_hi_x` forms below are the only lift this turn added.
   Three entries the counter cannot see at all, because their families are
   dispatched by *encoding* and no opcode name appears: `exp`, whose
   `Encoding::Exp` case hands the whole encoding to `LiftExport`, and
   `v_interp_p1_f32`/`v_interp_p2_f32`, whose `Encoding::Vintrp` case hands the
   whole encoding to `LiftInterp`. They are lifted - `gfx1030/solid` has always
   used `v_interp_p2_f32`, and `gfx1030/interppair` now reads parameter 0 through
   the pair (`v_interp_p1_f32` then `v_interp_p2_f32` into the same register) and
   exports it, so the draw reports `centre rgba: 255 0 0 255` against the
   triangle stage that writes 1.0 into red - so the reported total is a lower
   bound by three as well as an upper bound where a helper refuses deeper.
   Two instructions have no SPIR-V equivalent and are
   emulated instead of refused: `v_cvt_pkrtz_f16_f32` truncates the sign-magnitude
   mantissa by hand (exponent rebias, saturation to infinity, flush of a magnitude
   below the smallest half normal to a signed zero) because no SPIR-V conversion
   states a rounding mode, and `v_mul_legacy_f32` applies the DX9 zero rule with a
   select pair. `v_dot2c_f32_f16` and `v_dot4c_i32_i8` accumulate through the
   existing dot helpers. The float buffer atomics stop being a refusal the same
   way: `buffer_atomic_fmin`/`fmax` lower to `OpAtomicFMinEXT`/`FMaxEXT` from
   `SPV_EXT_shader_atomic_float_min_max` with a physical pointer to float, and the
   harness enables that extension's `shaderBufferFloat32AtomicMinMax` feature. A
   device without the feature would need a compare-exchange loop instead; the
   atomic itself is the better mapping where it exists. The typed MUBUF forms
   (`buffer_load_format_x/xy/xyz/xyzw` and their stores) lift through the same
   measured format table: their layout is V# descriptor data, which is runtime
   state, so the pipeline states it with `--buffer-format <number << 4 | data>`
   and an unstated layout is refused rather than guessed.
   `gfx1030/typedmubuf` reads 8_8_8_8_UNORM (code 56) and needs 128/255, 1.0, 0.0
   and 64/255 from the fixture word.
   The d16 variants stay refused, and the reason recorded here is not a driver
   defect: an earlier version of this note claimed one, and that claim was
   wrong. The word `0x43004000` is 1124089856, and the fixtures were seeded with
   1124098048, which is `0x43006000` - low half `0x6000` (512.0 in half
   precision), high half `0x4300` (3.5). The plain `buffer_load_format_xy`
   returned exactly 512.0 and 3.5, which is correct for the word it was given,
   and every probe that appeared to show a masking defect returned the mask of
   that same word: `And(0x43006000, 0x2000)` is `0x2000`, and
   `And(0x43006000, 0xFFFF)` is `0x6000`. So the 16-bit float load path is
   correct, no driver defect was ever demonstrated, and the workarounds that were
   tried (shift masks, byte assembly, a second load, a V# device-address read, a
   Private round trip) were chasing a constant that was never the intended one.
   The d16 forms are refused until a device that implements 16-bit conversions
   is available (see the software-device note below).
   `--buffer-abi ssbo` states that the descriptor *is* the harness buffer at
   binding 0, which is what the test ABI means for a buffer: the byte offset
   indexes the buffer directly, the address stays 32 bits because the buffer is
   small, and no physical pointer is formed. That matters because a software
   Vulkan implementation does not implement `SPV_KHR_physical_storage_buffer`,
   nor the 64-bit `OpUConvert` a machine address needs - it aborts the module
   with "Unknown non-terminal instruction UConvert" - so this ABI is what lets a
   buffer fixture execute without the vendor driver. A buffer atomic refuses
   under it (`SR-GFX-LIFT-098`): the IL atomic carries a machine address, and
   the test-buffer path has no atomic that updates an index, so emulating one
   with a load-modify-store would race across lanes.
   The typed and plain buffer fixtures now run there: `typedmubuf` reads
   128/255, 1.0, 0.0 and 64/255 from `0x4000FF80`, `tbuffer` reads 2.5 through
   a 32_FLOAT MTBUF load, `tbufferxyzw` round trips 1.0..4.0 through the typed
   store and load at 0 and +8, and `bufferwide`/`buffernarrow` reproduce their
   interpreter words.
   One measurement cost an afternoon and is worth recording: `typedmubuf` first
   returned values that looked like a driver miscompile because it wrote its
   results back over the word it had read. A dispatch runs a whole workgroup, so
   a lane can read a result another lane has already stored, and the value then
   depends on the wave's timing rather than on the load. The fixture now keeps
   its source word intact and writes to dwords 4..7. A fixture that asserts a
   value must not race with itself.
   The eight d16 typed-buffer forms (`buffer_load_format_d16_x/xy/xyz/xyzw` and
   their stores) lift: the surface word is converted through the format as any
   typed access is, but the register layout packs two halves per register, so a
   load narrows each component to a half and merges it into its lane, and a store
   takes the half apart and widens it before the converter sees it.
   `gfx1030/typedbufd16` loads and stores the word 0x43004000 of a 16_16_FLOAT
   surface - 2.0 in the low half, 3.5 in the high - and requires the same word
   back from the load, from the surface after the store, and from the reload.
   The `_d16_hi_x` pair differs only in which lane it touches:
   `buffer_load_format_d16_hi_x` lifts component 0 into the *high* half of its
   destination and leaves the low half as the destination already held it, and
   `buffer_store_format_d16_hi_x` narrows the high half of its source.
   `gfx1030/typedbufd16hi` writes 0x43004000 to its own surface word (so a
   caller's seed does not decide the result), keeps 7 in the low half of the
   destination, and requires 0x40000007 from the load, 0x00004000 from the
   surface after the store and 0x00004000 from the reload - which is what the
   interpreter reports and what the RX 9060 XT printed.
   Both halves of the conversion are emulated in 32-bit integer operations
   instead of `OpFConvert`, because a device that implements no 16-bit
   conversions aborts a module that uses them ("Unknown non-terminal instruction
   FConvert"): widening is nine operations (exponent rebase, mantissa shift, then
   the subnormal and non-finite cases selected), narrowing is eleven (round to
   nearest even by adding half an ulp less the even-bit tie, with the carry
   allowed to increment the exponent, then the subnormal and overflow selects).
   With that, the d16 fixture executes on the software device and prints
   0x43004000 for the loaded word, for the surface after the store and for the
   reload; the software run went from 73 modules executed with 27 unsupported to
   76 with 24.
   That change also made `tbufferstore` executable there for the first time. An
   earlier note here recorded it as disagreeing with the interpreter
   (0x00C00000 against 0x00BFFF80); that was wrong, and the number came from a
   module translated before the last conversion fix, not from a run. With the
   current binary the device prints 0x00BFFF80, 0x43004000, 0x8000FFFF and
   0x00004000 - exactly the four words the test requires - and the two isolated
   stores reproduce their own words as well.
   The round trip through both emulations is the identity for every normal value
   and for both infinities, and it is *not* the identity where the hardware is
   not either: a subnormal half flushes to a signed zero. A NaN used to come back
   as an infinity, because the narrowing checked the exponent alone; the mantissa
   now decides, so 0x7E00 round trips as 0x7E00 and the payload survives. The
   device runs of 0x7E007E00, 0x7C007C00, 0x3C00C000, 0x7BFF4300 and 0x00005555
   all return their seed, and the interpreter test requires the same five.
   `image_load_by2` and `image_load_by4` read two or four horizontal elements
   from the base coordinate, one register each, so they lift as that many plain
   storage-image reads at x, x + 1, ... - the pattern the ISA describes and
   nothing more. Their fixtures are hand-encoded: the ROCm toolchain has no
   mnemonic for either form (it prints the words back as `.long`), so the MIMG
   opcode field, bits 25..18 of the first word, is patched by hand from a plain
   `image_load` word. `gfx1030/imageloadby` reads four elements from (0,0) and
   two from (1,0) out of the harness storage image, whose red channel holds 1, 2,
   3 and 4 along row zero: SwiftShader printed 1.0, 2.0, 3.0, 4.0 and then 2.0
   3.0, and the interpreter test requires the same six words.
   `image_store_by2` and `image_store_by4` are the write side of the same pair:
   two or four horizontal elements from consecutive registers, one component
   each. The other three channels are written as zero, which is what a
   one-component surface means; on a four-channel surface the store would clear
   them, and a fixture that relies on the full texel should use the plain store.
   Their fixtures are hand-encoded by the same opcode-field patch, and both are
   read back with the matching load form: `gfx1030/imagestoreby` writes 11, 22,
   33 and 44 along row zero and 55, 66 along row one, and SwiftShader printed
   exactly those six values.
   The `pck` family stays refused, and not for want of effort: its register
   packing (how many 8- or 16-bit components share a dword) is not in the ISA
   XML, and a software device can only execute the layout this backend emits, so
   it cannot establish what the hardware does. Measuring it needs the vendor
   device, which this work does not use.
   The GWS forms (`ds_gws_init`, `_sema_v`, `_sema_br`, `_sema_p`,
   `_sema_release_all`, `ds_ordered_count`) address a device-wide counter block
   that no single workgroup owns. What lifts is the workgroup's share of it: each
   resource becomes a dword in the workgroup's own memory at 960 + the resource
   id, and the semaphore operations are a load, the arithmetic and a store on
   that dword - so a program that relies on one workgroup meeting another is not
   preserved, and the note says so rather than pretending otherwise.
   `ds_gws_barrier` waits for a number of *workgroups*, which no workgroup-scope
   construct expresses at all, and it refuses by name (`SR-GFX-LIFT-103`).
   `gfx1030/gwsops` inits the counter, increments twice, decrements once, releases
   five in bulk, clears it and then takes an ordered count: SwiftShader printed
   6, 0, 1 and 0 for the four reads, the last being the value the ordered count
   returned rather than the count it left. The decode needed one measurement to
   get right: for GDS the data register arrives in the operand the table calls
   `DsAddr` (a `ds_gws_init v1 offset:0` decodes as `dest:0 addr:1`), and
   `ds_ordered_count` names its packer there instead of a count, which is why
   reading it as one added the address - 3840 - to the counter.
   The sixteen `image_sample*_o` forms lift: the first address dword holds the
   texel offset (x in bits 0..7, y in 8..15, each signed) and the coordinates
   start one dword later. SPIR-V states a texel offset as *constant* data - the
   `ConstOffset` image operand - and this device reports
   `shaderImageGatherExtended = false`, so the dynamic `Offset` operand is not
   available either. The lift therefore folds an offset the program states as a
   constant: a `v_mov_b32` of an immediate in the same basic block, tracked per
   block so a value another path wrote is never read here. A computed offset is
   refused with `SR-GFX-LIFT-099` rather than folded into the coordinates.
   `gfx1030/imagesampleo` samples (0.125, 0.125) with offset (1, 0), which must
   read texel (1,0) = 2.0 while the plain sample beside it stays at (0,0) = 1.0,
   and then samples (0.375, 0.125) with offset (-1, 0), which must come back to
   texel (0,0) = 1.0 and so proves the field is sign-extended. SwiftShader
   printed 2.0, 1.0, 1.0 for the three samples; the interpreter test requires the
   two distinct offset descriptors and the same three words.
   The gather keeps the same offset dword, so `image_gather4_o` and
   `image_gather4_lz_o` lift through the same path, and `image_gather4_lz` - which
   forces level zero, the level a gather reads without a `Lod` operand - is the
   same instruction with no offset. `OpImageGather` takes the const-offset after
   the gathered channel, because the channel precedes the image operands.
   `gfx1030/imagegather4o` gathers the footprint at (1,0) with offset (1, 0) and
   the one at (0,0) with none: the four texels (1,0), (2,0), (1,1), (2,1) hold
   2, 3, 6 and 7, and the hardware's register order delivers 6, 7, 3, 2 against
   5, 6, 2, 1 for the plain footprint. SwiftShader printed exactly those two
   groups and the interpreter test requires the first one; a dropped offset would
   make the two groups identical.
   A depth-reference gather (`image_gather4_c`, `_c_lz`, `_c_o`, `_c_lz_o`) is
   the same footprint with one comparison: the reference follows the coordinate
   pair (after the offset dword when the form has one) and each gathered texel
   becomes 1.0 or 0.0. It emits `OpImageDrefGather`, whose result is one
   component per texel, and it travels the comparison-sampler path the
   comparison samples already use, so it lands on the depth binding with its own
   sampler bank. The gather intrinsic's arity grew by one operand for the
   reference.
   `gfx1030/imagegather4co` gathers the footprint at (1,0) twice through the
   comparison sampler, with reference 0.4 and then 0.6: the D32 surface holds
   0.5 at level 0, so the first must report 1.0 for all four texels and the
   second 0.0. SwiftShader printed exactly that; the interpreter test requires
   the two references, the offset, the depth binding 9 with sampler 24, and the
   same eight words. A surface that is uniform per level cannot show the
   offset's effect, so the shifted-footprint evidence stays with
   `imagegather4o`.
   `_cl` is a level *clamp*, not a level: it bounds a level the implementation
   derives, and a compute invocation derives level zero, so the clamp cannot
   change the result there. `image_gather4_cl`, `_cl_o`, `_c_cl` and `_c_cl_o`
   therefore lift as their plain twins (with the offset and the depth reference
   where they have them), and the same form in a stage that derives a level is
   refused with `SR-GFX-LIFT-102`. `gfx1030/imagegather4cl` runs all four and
   SwiftShader printed 5, 6, 2, 1 at the origin, 6, 7, 3, 2 with the offset,
   1.0 four times for a reference below the depth and 0.0 for one above it.
   `image_get_lod` lifted once the emitter declared what a compute invocation
   lacks: a derivative group. The query needs `ComputeDerivativeGroupQuadsKHR`
   from `SPV_KHR_compute_shader_derivatives`, `OpExecutionMode
   DerivativeGroupQuadsKHR` on the entry point, and - a rule the validator
   enforced after the first attempt - both of the first two local sizes even, so
   the default workgroup is 32 by 2. Ordering mattered as much as presence: the
   capability and its extension are only legal in the header, before the memory
   model, and the first attempt emitted them after the function bodies, where the
   validator rejected the execution mode for a capability it had already emitted.
   The ordering was seen, not guessed: a temporary dump of the words that failed
   validation showed the capability and extension sitting after the function
   bodies (word 95 of the disassembly) instead of in the header. The dump was
   removed once it had answered the question - a compiler has no business writing
   files on a validation failure.
   With a degenerate derivative the device reports level zero and an extreme
   unclamped level: `gfx1030/imagegetlod` printed 0 and 0xFF7FFFFF (-FLT_MAX), and
   the interpreter places both at zero. The RX 9060 XT accepted the pipeline and
   SwiftShader runs the module too. Coverage does not move for this op - the
   counting tool already credited `image_get_lod` while the lift refused it, so
   the counter did not move when the behaviour changed.
   `image_sample_cl` is the same clamp on a sample: the third address dword
   bounds a level the implementation derives, a compute invocation derives level
   zero, so the sample reads the texel at the origin exactly as a plain sample
   does. `gfx1030/imagesamplecl` lifted and the RX 9060 XT printed 1.0 for it,
   the texel at (0,0) of level zero; a stage that derives a level is refused with
   `SR-GFX-LIFT-102`, as the clamped gather is. That removed one of the sweep's
   three designed refusals: 130 of 132 fixtures are accepted now, with
   `imageloadmip` (a storage image cannot name a level) and `mubufatomic` (a
   typed access needs `--buffer-format`) left.
   A gather at a stated level or with a bias has no SPIR-V spelling at all: the
   validator rejects a `Lod` operand on a gather ("Image Operand Lod can only be
   used with ExplicitLod opcodes and OpImageFetch"), and a bias needs a
   derivative group. Those twelve forms refuse with `SR-GFX-LIFT-101` and the
   mnemonic, which is the whole of the gather family that SPIR-V cannot express.
   Two assembler-level fixes came with them: the image binding identity now
   carries the comparison, because one T# can name both a colour and a depth
   surface and the depth bank is a different binding; and two images of the same
   kind share one `OpTypeImage`, because Vulkan forbids duplicate non-aggregate
   type declarations.
   The coarse-derivative family lifts as a gradient sample, because that is what
   it is: the ISA description says the "coarse derivatives are provided by the
   address registers", and the assembler settles the layout by refusing a shorter
   block - `image_sample_cd` needs six address dwords, exactly the two
   coordinates and the four gradient components `image_sample_d` takes, and
   `image_sample_c_cd` needs seven, exactly like `image_sample_c_d`. A
   program-supplied gradient states the granularity through its values, so the
   two families differ in what the hardware does with them and not in the SPIR-V
   they mean: `OpImageSampleExplicitLod` with `Grad`, in any stage.
   `gfx1030/imagecd` samples (0.125, 0.125) with a gradient of 0.5 texels per
   unit, which is LOD 1 over the 4x4 level 0, then with the same gradient packed
   as two halves per dword (`_g16`), then with no gradient, then through the
   offset spelling; the RX 9060 XT printed 101.0, 101.0, 1.0 and 101.0, and
   SwiftShader runs the module too. The `_g16` forms widen each packed pair with
   the same half emulation the d16 buffers use, so the scratch word 0x00003800
   becomes f16 0.5 = dx.x and not dx.y.
   That work also uncovered a silent wrong answer that the counter had been
   crediting: `image_sample_c_d_o` was in the list of recognised forms, but the
   lift read its depth reference and then stopped, so the four gradient dwords
   were never read and the sample compared at level zero against a colour binding
   rather than the depth one. `gfx1030/imagesamplecdo` is the fixture that fails
   on the old lift and passes now: one gradient of 0.5 selects level 1 (0.9) and
   answers true for a reference of 0.7, no gradient stays at level 0 (0.5) and
   answers false.
   Image float min/max are the buffer ones' siblings: `OpImageTexelPointer`
   gives a pointer to the texel and `OpAtomicFMinEXT`/`OpAtomicFMaxEXT` do the
   operation, so the image is declared R32f and its texel pointer points at a
   float rather than a uint. The capability scan that used to look only at
   buffer atomics now sees the image ones as well, and `SR.VkRun` enables
   `shaderImageFloat32AtomicMinMax` beside the buffer bit. A new `--storage r32f`
   gives the harness a storage surface to bind at binding 1 - a linear, host
   visible R32_SFLOAT image seeded by `--image-init` and printed as a `storage:`
   line after the buffer words - because until now no storage image was ever
   executed, only compiled.
   `gfx1030/imageatomicfmin` seeds its texel at 2.0, takes a 2.5 minimum (which
   leaves it and returns 2.0), a 4.0 maximum, and then a 3.0 minimum: the final
   texel is 3.0 only if the maximum really wrote 4.0. The RX 9060 XT reports
   2.0 for the returned value and 3.0 for the texel.
   The first version of that fixture was wrong in a way worth recording: a
   dispatch runs a whole workgroup, every lane hit the same texel, and the last
   lane's write won, so the returned values looked like the *new* values and the
   lift looked broken. An integer probe settled it - with a seed of 1084227584
   and 64 lanes adding one, the returned word was the seed plus 63 and the texel
   the seed plus 64, which is the old-value semantics the ISA promises. The
   fixture now asks for values whose outcome does not depend on the lane order.
   While doing that, `SR.VkRun 1` turned out to ignore a one-digit word count, so
   it printed sixteen words instead of one; the positional count now accepts a
   single digit as well.
   A comparison sample with a bias, `image_sample_c_b`, needed a mode of its own:
   the four address dwords are the coordinates, the reference and the bias, and
   the bias is not a level - it shifts the level the implementation derives. The
   emitter states `OpImageSampleDrefImplicitLod` with a `Bias` operand in a
   fragment stage and `OpImageSampleDrefExplicitLod` with the bias as the level
   everywhere else, which is the same split the plain bias already used.
   `gfx1030/imagesamplecb` compares a 0.7 reference with a bias of 1.0 (the 0.9
   surface, true) and with a bias of 0.0 (the 0.5 surface, false); the software
   device reports 1.0 and 0.0. The first attempt emitted nothing at all, because
   the form was added to the sample-mode table but not to the branch that reads
   the coordinates - the IL held only the stores, which is worth knowing as a
   failure shape. The offset spelling, `image_sample_c_b_o`, had been worse than
   unlifted: it reached the sample branch through the offset rule with no
   reference and mode zero, so it sampled like a plain offset sample. It takes the
   same path now.
   `image_msaa_load` is not an opcode at all. The assembler encodes it as
   `IMAGE_LOAD` - opcode 0, the same as a plain load - with the `2D_MSAA`
   dimension, and the table carried a fabricated entry at opcode 128 that no
   encoding produces; it also claimed a number belonging to another MIMG
   instruction. That entry is gone, and the lift recognises the form from the
   decoded dimension: a 2D_MSAA load reads samples, its dmask bits name samples
   rather than components, and SPIR-V reads one sample per `OpImageRead` through a
   `Sample` operand. The third address dword, which the ISA calls a
   "user-specified fragment ID", is left unused.
   Three capability numbers had to be measured rather than recalled. `spirv-as`
   says `StorageImageMultisample` is **27** - not the 25 I wrote first, which
   validated cleanly as another capability while leaving the multisample image
   illegal, which is why the module looked correct and failed: the emission was
   right and the number was wrong. `StorageImageReadWithoutFormat` is 55, and
   SwiftShader *aborts* on it ("Unsupported capability 55", then
   `texelSize: 0`), so an unknown-format surface is not runnable here. Vulkan
   also requires `OpImageRead`'s result to have four components
   (VUID-StandaloneSpirv-Result-04780), so the declaration keeps the R32f format
   and the read returns the four-component texel, taking component zero of the
   sample.
   `SR.VkRun --msaa` binds a 4x `R32_SFLOAT` surface cleared to 0.5 with
   `shaderStorageImageMultisample` enabled, and `gfx1030/imagemsaa` reads four
   samples of it. On the software device the four words are 0.5 each and
   validation reports no error. The clear is the only seeding available: a
   buffer-to-image copy cannot address a sample of a multisampled image, so the
   fixture proves the sample reads happen, not that a different sample index
   returns a different texel.
   The coverage counter could not see this instruction, because it counts table
   entries and `image_msaa_load` has none: it is not an opcode. It now carries two
   tables for the work the derivation cannot see, each entry verified against the
   source so a stale one fails loudly instead of inflating the report:
   `encoding_dispatched` for the families whose dispatcher hands a whole encoding to
   one lift (`exp`, `v_interp_p1/p2`), and `FIELD_KEYED` for the instructions told
   apart by a field (`image_msaa_load` by its dimension, the packed-half gradients
   by their modifier bit), which are added to both the decoded and the lifted
   count. Typed-buffer forms also stopped taking a component count of four by
   default: every count is named and an unknown form refuses, which is both better
   code and visible to the counter. Together that moved gfx1030 from 968 of 1021 to
   981 of 1030 with no new lift in the first step - a report that had been hiding
   thirteen instructions.
   Two instructions that no direct spelling covers are emulated rather than
   refused, and both emulate the hardware's *meaning* rather than its encoding.
   `s_memrealtime` is a 64-bit real-time counter; SPIR-V has exactly one clock,
   `OpReadClockKHR` from `SPV_KHR_shader_clock` (capability 5055), so the pair
   reads that clock. The difference is stated rather than hidden: the hardware's
   counter is wall-clock nanoseconds, the shader clock counts
   implementation-defined ticks from the start of the device. A shader that
   subtracts two reads - the usual reason to read it - is unaffected; one that
   compares against an absolute timestamp is not, and no encoding can make that
   true on this target. `gfx1030/memrealtime` reads the counter twice and stores
   the difference of the low words.
   The 64-bit float minimum and maximum are the other case, and the ISA naming had
   to be measured before the lift could be written. RDNA2 spells them
   `buffer_atomic_fmin_x2`/`fmax_x2`, where `_X2` is the 64-bit form; the
   `*_min_num_f64` names in the RDNA3/LLVM tables are newer, and this assembler
   rejects them for gfx1030 with "invalid instruction" - the first fixture was
   written with the newer name and would not assemble at all. The lift maps them
   to the float min/max kind with a 64-bit width, the emitter emits
   `OpAtomicFMinEXT`/`OpAtomicFMaxEXT` with capability 5613
   (`AtomicFloat64MinMaxEXT`, measured with `spirv-as`; the 32-bit form is 5612
   and a module that uses only the wide form declares only 5613), and the
   interpreter has a wide branch that operates on doubles.
   One emitter detail is worth recording because it looks like a type bug and is
   not: the IL carries a 64-bit atomic's operand as the u64 register pair, so the
   type table has no `F64` float for the emitter to look up, and the first attempt
   failed with `SR-SPV-001: invalid type id`. The emitter now declares
   `OpTypeFloat 64` itself when a 64-bit float atomic is present, and the
   `Float64` capability with it.
   Neither can be dispatched here: SwiftShader aborts on `Int64` before it reaches
   the clock or the double, so the gate skips both with the capability named. What
   is checked is the lift, the module's validity, the descriptor (`MinFloat`, 64
   bits), the capabilities (5613, not 5612; 5055) and, for the atomic, an executed
   model assertion: seeded with 3.0 and given 2.0, the wide branch returns 3.0 and
   stores 2.0, which no 32-bit branch can produce.
   The clamp on a gradient sample is refused with `SR-GFX-LIFT-104`. The clamp
   is a ceiling on the level and SPIR-V states only a floor (`MinLod`); the
   implicit-level clamp forms still lift in a compute stage because the level
   there is zero, which a ceiling cannot lower, but once the level comes from
   gradients the program supplies that argument fails. The sixteen clamped
   forms are recognised from their mnemonic rather than listed as opcodes, so
   the coverage report keeps counting them as unlifted instead of crediting a
   refusal as a lift.

   The retail pack arrived and the first shader parsed as a container but decoded
   nothing, for two layout reasons. The pack's XDAT index measures every offset
   from four bytes *before* XDAT - the table, the hash entry and the XBCH entry are
   all four lower than the data they name - while the two published readings
   measure from the part; the parser now validates both bases and lets the XBCH
   magic of a stage entry decide. And a record's code blob begins with a 24-byte
   signature, not with an instruction: LLVM decodes its first word (`0xd58067ff`)
   as `.long`, and the pack's reference disassembly begins exactly 0x18 bytes in
   for every one of 40 sampled shaders of every stage. The signature is recognised
   by that word (a VOP3-class encoding whose opcode 0x180 is outside the set),
   so a fixture whose code starts at byte zero is unaffected, and the container
   records the skip in its notes.
   Decoding then needed two instructions the corpus never used: `s_inst_prefetch`
   (SOPP 32, a cache-ahead hint with a single simm16 and no dataflow, lifted as a
   no-op like `s_clause`) and `v_mul_legacy_f32` in its VOP3 spelling (opcode
   263), which title content uses with an output modifier.
   With those in place `tests/pack.ps1` measures the pack: 396 evenly sampled
   shaders, 1 translating all the way to SPIR-V, and the rest grouped by blocker.
   The largest group is not an instruction at all - 138 of 396 are refused by
   `SR-GFX-LIFT-032`, "stage has no execution model yet", and the stage mix of 200
   sampled shaders explains it: 92 fragment, **68 mesh**, 27 compute, 12 vertex and
   1 geometry. Mesh shaders are a third of the title and the IL has no execution
   model for them, so the next step the data names is the mesh stage, not another
   opcode.
   The mesh stage was the next thing to make reachable, and it needed two lines:
   `--stage mesh` was rejected by the CLI, so the backend's mesh paths
   (`OpSetMeshOutputsEXT`, `MeshEXT`, mesh output variables) could never run, and
   the lift refused `Mesh` as a stage without an execution model. Both now name the
   stage: `gfx1030/meshngg` translates and validates clean, and the 138
   `SR-GFX-LIFT-032` refusals in the sample vanish - every one of them decodes into
   a concrete gap instead.
   The first of those gaps is a decoder defect, not a missing table entry: SOPK 21
   is `SOPK_INST_LITERAL`, the eight-byte form of `s_setreg_imm32_b32`, and the
   decoder sized it as four bytes, so the literal word was read as the next
   instruction. The literal operand kind now makes an instruction eight bytes, and
   the lift accepts the write when it targets the flat-scratch base
   (`FLAT_SCR_LO`/`FLAT_SCR_HI`, hardware registers 20 and 21), which cannot reach
   a value the model computes because the model has no scratch; any other hardware
   register is refused with `SR-GFX-LIFT-096`. With that, the pack's mesh shader
   decodes from offset 4 to offset 532.
   The remaining gaps were mapped to their mnemonics with the pack's own reference
   disassembly, by decoding until a diagnostic and reading the instruction the
   disassembler lists at that offset: `sop1 10` is `s_wqm_b64` (19 of 45 sampled),
   `sop1 9` is `s_wqm_b32`, `sop2 21` is `s_andn2_b64`, `vop3 836` is
   `v_perm_b32`, and `vop2 0` is not an opcode at all - it is the second word of an
   SDWA instruction (`v_cvt_f32_u32_sdwa dst_sel:DWORD src0_sel:WORD_1`), which is
   eight bytes and which the decoder does not model. That last one is the largest
   remaining group (121 of 396) and a decoder feature rather than a table entry.
   Note that `s_wqm_b32`/`b64` and `v_perm_b32` already appear in the table at SOP1
   28/29 and VOP3 580 - the numbers of a later generation - so the base table needs
   them at 9/10 and 836 for this content.
   The pack sweep after the image-addressing, VOP3P and med3 work reads:
   `SR-GFX-LIFT-099` 105 (a 64-bit read of EXEC or VCC), `vop3 834` 74
   (`v_interp_p1ll_f16`, a vertex attribute fetch in the NGG stage), `SR-GFX-LIFT-082`
   62 (a descriptor loaded from memory with `s_load`), `SR-GFX-LIFT-004` 25 (a branch
   target that is not an instruction boundary), `vop2 45` 19, `sop1 33` 17
   (`s_swappc_b64`), `vop3 865` 13 (`v_writelane_b32`), `SR-GFX-LIFT-041` 11,
   `vop2 33` 10, `vop3 136` 10 (`v_cmp_class_f32`), `vop3 320` 9, `vop2 0` 8,
   `sop1 58` 8 (`s_andn2_wrexec_b64`). One shader of the 396 translates end to end.
   Three of those are architectural rather than tabular, and the reason matters:
   the descriptor heap cannot be solved by the lifter at all, because the T#/V# is a
   run-time value loaded from memory and SPIR-V requires image descriptors at
   pipeline creation - it needs either a binding map from the title's runtime or
   bindless descriptor arrays, which the IL does not model; `v_interp_p1ll_f16` in
   these shaders is attribute fetch for the ES/NGG stage, not pixel interpolation,
   so it needs that stage model and cannot be checked on a device without a mesh
   pipeline; and the 64-bit EXEC/VCC reads need a decision about what a mask means
   in a one-invocation model (the invocation's lane bit, or an opaque round-trip
   value), because the second choice can be silently wrong for a shader that tests
   a bit.
   Below the decode gaps sit the lift gaps: `SR-GFX-LIFT-041` (11) and
   `SR-GFX-LIFT-012` (5) are register-form limits, and `SR-GFX-LIFT-091` (3) is
   the descriptor heap -
   a title shader loads its V#/T# through `s_load` from memory rather than being
   handed one in user data, so the image descriptor is not statically known. That
   is the architectural gap behind most of the remaining graphics shaders, and it
   is why the pack's compute shaders translate furthest.
   None of that is measured on a vendor GPU any more. A hung AMD driver took the
   desktop down with it while these probes ran, so `SR.VkRun`, `SR.VkDraw` and
   `SR.ISAProbe` now refuse to create a device unless `VK_ICD_FILENAMES` names a
   software implementation, and the refusal happens before any Vulkan call: the
   vendor driver is not even loaded. `SR.ISAProbe` and the ISA round trip are
   consequently dead tools, and the driver's disassembly is no longer evidence
   this project produces.
   Turning the Khronos validation layer on against the software device - which is
   what `tests/validated.ps1` does now - then found that the harness itself had
   been breaking the rules, in two places badly enough to explain a driver fault:
   the shader buffer was created with `VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT`
   while its memory was not allocated with `VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT`
   (so every physical pointer the shader formed was undefined, and the buffer
   atomics and test-ABI stores all wrote through it), and a linear-tiled
   `R32G32B32A32_SFLOAT` surface was bound as a storage image although that format
   has no storage-image feature and allows a single mip level. Both are fixed: the
   allocation carries the flag, the sampled surface is optimal-tiled and seeded by
   a buffer-to-image copy, and the storage binding gets its own optimal-tiled
   image. The depth surface declares depth-attachment usage, both mips are
   transitioned before a descriptor reads them, and the objects are destroyed.
   The gate reports whatever the layer says and fails on a single error; today it
   reports none for `gfx1030/imagecd`, with the words 101.0, 1.0, 101.0.
   The graphics gate had to fix two things before it could assert anything. The
   first is that every draw on the software device *failed*: the crash was inside
   `vulkan-1.dll` under `RTSSVkLayer64.dll`, a third-party overlay registered as an
   implicit Vulkan layer, which hooked `vkCreateDevice`. `SR.VkRun` and `SR.VkDraw`
   now set `VK_LOADER_LAYERS_DISABLE=~implicit~` unless the caller already chose,
   which disables implicit layers and leaves an explicitly requested one - the
   validation layer the gate enables - alone. The second is that `SR.VkDraw`
   enabled `geometryShader` unconditionally, so a device without it failed device
   creation; the feature is now queried first.
   With those fixed the pair rasterises: 2080 of 4096 pixels and a red centre, on
   SwiftShader. The same gate then draws `gfx1030/imagesamplebfrag` - a fragment
   stage that samples a two-level image once with a bias and once plainly and
   exports whether the biased sample reached a level-1 texel - and gets the same
   red centre, so the sampling path is exercised through a rasterised pipeline and
   not only through a compute dispatch.
   That fixture first made the device abort: the module declared Int64. The reason
   was ours - the lifter typed `wave.ballot` as u64 unconditionally and truncated
   it to 32 bits for a wave32, so every module that reads VCC carried a 64-bit type
   and a conversion for a value that never exceeds 32 bits. The ballot is now typed
   by the wave width, the truncation disappears with it, and the module's
   capabilities are Shader, GroupNonUniform and GroupNonUniformBallot alone. The geometry stage is a different matter and the finding matters:
   the software device reports **no geometry stage** and silently ignores a
   pipeline that names one - it prints `Unsupported capability 2`,
   `ExecutionModel: 3`, `EmitVertex` and `EndPrimitive`, then draws anyway with the
   geometry shader doing nothing. Three earlier sweep rows read `via draw` for
   exactly that reason, and one of them ("triangle+geometry_read+solid") drew only
   because the vertex stage alone covers the screen. `SR.VkDraw` now refuses a
   geometry pipeline on a device without the stage, the sweep reports those rows as
   skipped, and `tests/graphics.ps1` records the skip rather than a pass.
   The user-data path was the last of these with no assertion behind it, and it
   needed two fixes in the CLI before it could have one. `--user-data` appended to
   whatever `--user-data-push` had reserved, so stating values after declaring the
   block produced a block of the wrong length with the values at the end; it now
   states the block from its first word. And `--interpret` called the model with
   default options, so the user data it had been told about never reached it and the
   oracle read zeros. `gfx1030/userdatavalues` stores `s0 + s1`, `s0 * s2`,
   `s2 - s0` and `s3`; with the block `7, 9, 256, 74565` both the dispatch and the
   model report 16, 1792, 249, 74565, and a block of zeros would report four
   zeros - so the gate is testing the push, not a default.
   The control-flow gate found a backend defect the image fixtures could not:
   `gfx1030/flow2` needs an inner loop nested in an outer one, and a pointer value
   (an `alloca`'s result, or a phi of pointers) crosses a block boundary there. The
   emitter spilled every value whose definition sits in another block into a
   Function-class variable, and a variable whose pointee is a pointer is illegal in
   Logical addressing - the module failed validation with
   `%64 = OpVariable %_ptr_Function__ptr_Function_uint Function`. Pointers are no
   longer spilled: an alloca already names one variable for the whole function and a
   phi of pointers is an SSA value that dominates its uses, so both reach every use
   without a copy. That is the first defect in the structuring and spilling path
   that any fixture has exposed, and it needed a nested loop to appear.
   The same pass removed a decoding fiction: sixteen MIMG table entries claimed
   opcodes 162..239 for the packed-half sample family, but the packed-half
   gradient is a modifier bit rather than an opcode - llvm assembles
   `image_sample_d_g16` to the same opcode as `image_sample_d` - so those entries
   could never match and instead claimed opcode numbers that belong to other MIMG
   instructions. They are gone.
   The bit that distinguishes them is **dword0 bit 0**, measured by assembling
   `image_sample_d` and `image_sample_d_g16` with the *same* vdata and vaddr: the
   two encodings then differ only there (`F0880F08` against `F0880F09`), and the
   address block is two dwords shorter for the packed form. The earlier candidate,
   dword1 bit 10, was an artefact of giving the two variants different vdata - bit
   10 is part of the vdata field.
   A packed-half gradient is now read as two dwords and widened into the four
   components a `Grad` operand needs, and `gfx1030/imagesampleg16` samples with an
   x derivative of f16 0.5 packed in the low half: the software device reports
   101.0, the level-1 texel, exactly as the f32 spelling does. The flag is consulted
   only on the gradient forms, because dword0 bit 0 is also set by the 2D_MSAA
   dimension (a multisampled load encodes dword0 as `0x31`) and the ISA defines
   packed halves only on the gradient family.
   The numbers say the lifter covers 94% of what the
   tables decode; the gap is decoding, not lifting. A case counts as lifted
   when its body does more than report the instruction unlifted: the test is
   whether the first statement is an error return, so a body that lifts and
   then refuses one shape (a buffer format it cannot convert) still counts,
   while a label whose whole body is a refusal does not. A refusal span ends at
   the case's own statement terminator; taking it to run to the next label
   anywhere in the file crossed function boundaries and hid eight `MTBUF`
   formats and `v_interp_mov_f32` that were being lifted all along. The count is
   still an estimate in both directions: a case can call a helper that refuses
   deeper, and a family dispatched by encoding rather than by opcode
   (flat/global, MIMG, EXP, typed buffers) is attributed only when its op names
   appear in the lifter, so `Exp`, `v_interp_p1/p2` and the typed-buffer stores
   read as unlifted while their fixtures run. The decoded count is exact. The
   title shader-pack sweep needs real data.
8. **Mesh output (done).** `SR.VkRun --mesh` enables `VK_EXT_mesh_shader` with
   `meshShader` and Vulkan 1.3 dynamic rendering, creates a graphics pipeline
   whose only stage is the mesh stage with rasterization discarded, and draws
   with `vkCmdDrawMeshTasksEXT`. `SR.VkRun` keeps the shader's buffer in
   device-local memory and uses a host-visible staging copy with an upload and a
   download around the dispatch, because Vulkan only guarantees atomic
   operations on device-local memory. `shader-recomp --mesh` lifts an NGG program
   into a `MeshEXT` module: the staged exports become mesh vertices at the
   dynamic emitted index (`MeshVertexPosition`), the program end closes the one
   triangle and announces both counts (`MeshPrimitiveVertices`,
   `SetMeshOutputs`), and the emitter declares the two `Output` arrays the
   extension wants - a `Block` struct with the `Position` builtin, and a
   `uvec3` array decorated `PerPrimitiveEXT`. `gfx1030/meshngg` is the fixture
   (three vertices, one triangle); the interpreter checks the published
   vertices, primitive and marker, and the sweep reports it `via mesh`.
   Every staged register past the position is published too: `MeshVertexAttribute`
   stores it at the location the geometry path gives that register, in a second
   `Output` block with four members decorated `Location 0..3`. The two blocks are
   separate because Vulkan forbids mixing a `BuiltIn` member with plain ones in
   one structure. `gfx1030/meshngg` stages a red colour in its second register and
   the interpreter now reports it at location 0 for all three vertices, while
   `SR.VkRun --mesh` on the RX 9060 XT still returns the fixture's 0xBEEF marker
   and spirv-val accepts the module.
   The verifier's first refusal is worth recording because it was my error, not
   the table's: `kSpecs` is an array *indexed by the enum value*, so the `Make`
   entry has to be in enum order. Inserting it one slot early shifted every spec
   after it by one, which is why a six-operand instruction was measured against a
   five-operand spec.
   The counts a module announces come from the program, not from the pipeline: the
   end of the program turns the number of staged exports into triangles (a strip
   over n vertices closes n-2 of them, written as vertex i, i+1 and i+2 for
   primitive i) and passes that to `OpSetMeshOutputsEXT`. Only the declared
   maximums stay pipeline state - SPIR-V states them as constants - and they are
   the staging capacity from `--gs-vertices` and the strip's maximum from it.
   `gfx1030/meshngg` exports three vertices and publishes one triangle;
   `gfx1030/meshngg2` exports four and publishes two, both device-verified.
   The allocation request is decoded too: `MSG_GS_ALLOC_REQ` (message 9) states
   the vertex count in `s3`, and when the program sets it to a constant the
   declared `OutputVertices`/`OutputPrimitivesEXT` and the staging area come from
   it instead of `--gs-vertices`. `gfx1030/meshnggalloc` sets `s3 = 4` and lifts
   with no vertex budget at all, declaring four vertices and two primitives; a
   run-time count leaves the maximums at the pipeline's staging capacity, because
   SPIR-V states the array sizes as constants.
   Limitation: position only.
10. **Comparison sampling (done).** `image_sample_c` reads the depth surface the
   harness binds at set 0 binding 9 through a comparison sampler at binding 24
   (`compareEnable`, `VK_COMPARE_OP_LESS`), with the plain samplers left at 16 so
   both kinds coexist. The IL image access carries a sample mode whose 4 means
   "compare the texel against this depth reference", and the emitter issues
   `OpImageSampleDrefExplicitLod` with an explicit Lod so a compute stage needs no
   derivative group. `gfx1030/imagesamplec` compares 0.25 and 0.75 against a 0.5
   surface and requires 1.0 then 0.0; the interpreter models the same comparison.
   This one cost a detour worth recording: the first attempt faulted the driver
   (0xC0000005) in every configuration, which looked like a driver limitation
   until a hand-written module with one `OpImageSampleDrefExplicitLod` returned
   1.0 through the same harness. The fault was the sampler bank arithmetic -
   comparison samplers were placed at `24 + (binding - 8)`, and the depth surface
   is binding 9, so the module asked for a sampler at binding 25 that the
   descriptor set does not have. The bank is now offset from 9, and
   `SR.ISAProbe` declares the same bindings so the driver probe can create the
   pipeline.
   `image_sample_c_l` adds the level: the depth reference and the level travel as
   the third and fourth address dwords (measured - swapping them makes the
   comparison follow the level instead of the reference), the IL access carries
   four operands, and the emitter passes the level to the same
   `OpImageSampleDrefExplicitLod`. The harness depth surface has two levels (0.5
   and 0.9), and `gfx1030/imagesampleclod` compares the same 0.7 reference at
   level 1 (true) and level 0 (false), so a lift that dropped the level would
   return one value twice.
   `image_sample_c_d` adds the gradient pair instead of the level: the depth
   reference sits in the third address dword and the four gradient components
   follow it (measured the same way), the IL access carries seven operands and
   the emitter issues `OpImageSampleDrefExplicitLod` with `Grad`.
   `gfx1030/imagesamplecd` uses a gradient of 0.5 texels per unit over a 4x4
   level 0, which is LOD 1, and returns true against the 0.9 surface there and
   false with zero gradients at the 0.5 surface. `image_sample_c_b` stays
   refused: its bias would ride the same driver behaviour that ignores a bias
   in a compute stage, so it cannot be verified here.
   The fragment branch is device-verified too: `SR.VkDraw` gained the binding
   path it never had - a two-level `R32G32B32A32_SFLOAT` image holding 1..16 at
   level 0 and 101..104 at level 1, a nearest sampler clamped to [0, 2], a
   descriptor set with the sampled image at 8 and the sampler at 16, and the
   layout transition and binding that go with them - and `gfx1030/imagesamplebfrag`
   samples once with a bias of 1.0 and once plainly, exporting whether the two
   differ in red. On the RX 9060 XT the draw reports 2080 of 4096 pixels and
   `centre rgba: 255 0 0 255`: the biased sample read a level-1 texel and the
   plain one stayed at level 0, which is the branch a compute stage never takes.
   Two emitter defects had to be fixed for that fixture to exist at all, both
   found by dumping the rejected words: the image declarations declared their own
   `uvec2` beside the wave-ballot one and beside a module's own, which Vulkan
   rejects as a duplicate non-aggregate type, and reusing the ballot's `uvec4` for
   the image result type then made a float sample return `uvec4`. The image
   vector types are now taken from the module or from the ballot declaration when
   the shape and element agree, and a float image keeps its own `vec4`.
   The bias itself is device-verified in a compute stage: on the RX 9060 XT
   `gfx1030/imagesampleb` returns 101.0 and 102.0 for the biased sample - the
   level-1 texels - and 1.0 for the plain sample beside it at the same
   coordinate, so the value does reach the sampler and does select the level.
   What is *not* verified is the emitter's fragment-only branch, which emits
   `OpImageSampleImplicitLod` with a `Bias` operand rather than an explicit
   level, because a compute stage has no derivatives to bias. Running that needs
   a pixel stage that samples, and `SR.Tools/VkDraw.cpp` has no descriptor
   infrastructure at all - no set layout, no pool, no push constants, and only
   the render target image - so verifying it means giving that tool a sampled
   image, a sampler and their descriptors before the fixture can exist.

Phases 5-6 extend the IL and the emitter, not the number of special cases: the
stages and resources already have IL declarations (`Module::inputs`,
`outputs`, `resources`, `executionModes`).

### 5a. Resource plan, from AnyPS5

AnyPS5 is the only RDNA2 (gfx1013, PS5) to SPIR-V recompiler with a shipped
resource model, and its shape is the one to copy:

- **Descriptors are values, not bindings.** A V#/T#/S# is decoded from guest
  memory: the shader's SRT walk (`s_load_dwordx4` from user SGPRs, or user data
  itself) is evaluated on the CPU, and the resulting descriptor words are
  either specialized into the module (formats, dimensions, compare/gather,
  swizzles) or carried as runtime metadata (`ResourceMetadata`) when the
  descriptor is only known per draw.
- **Two artifacts per stage.** A *registration* form reads descriptor words at
  run time and is pipeline-library friendly; a *specialized* form folds them
  into the module. AnyPS5 emits the first for pixel stages and the second for
  vertex stages, because a vertex buffer load would otherwise decode a V# per
  vertex.
- **Runtime tables become descriptor arrays.** A T#/S# whose offset the walker
  cannot evaluate (`key * stride + addend`) is planned as a `TableColumn` and
  bound as a variable-count `SAMPLED_IMAGE`/`SAMPLER` array indexed by a map
  buffer; a descriptor the walker *can* evaluate is selected and indexed at
  entry 0.
- **User data is a push constant block** (256 bytes, 128 per stage when
  libraries split the sets); buffers/images are buffer device addresses, for
  which our `TargetProfile::physicalStorageBuffer` is already enabled.
- **The ABI is shared with the host**: `RuntimeAbi.hpp`, `BdaAbi.hpp` and
  `ImageTableAbi.hpp` define the exact layouts the driver fills, which is how
  the recompiler stays independent of the guest memory it cannot see at
  compile time.

For this project the same layering applies with a smaller host: decode the
descriptor from user data (or a literal `s_load`), specialize what is constant,
and bind what is not as one SSBO/image array; the test ABI already gives set 0
binding 0.

User data is seeded today as constants (`LiftOptions::userData`, `--user-data`),
which is the specialization half: the console's root constants and a descriptor
whose base the host tells us in advance. The next step is the other half, a push
constant block the harness fills with the device address it actually bound, so a
fixture can hand a real V# to a `buffer_load_dword` and the module reads guest
memory through a buffer device address.

## 7. Open questions that need real bytes

- XBCH size fields: `u32` at `+0x08`/`+0x10` or `u64` at `+0x08`/`+0x10`.
  Resolvable from one container: decompress and compare.
- FSSM record table vs direct code pointer (section 2).
- Which stage variants a title actually ships, and whether NGG programs carry
  a separate ES record.
- Xbox-specific scalar instructions or `s_setreg` usage that RDNA2 desktop
  code does not contain.
- Whether any shipped stage is wave32 in practice.

## 8. References

- XCL, `crates/xcl/src/gpu/xbox.rs` and `docs/specs/2026-11-20-xcl-design.md`:
  container layout, FSSM direct pointer, wave64-on-wave32 execution notes.
- VIctory, `crates/victory-shader/src/native.rs`, `io.rs`, `gfx10/`: record
  table, root layout and used-resource tables, stage IO, interpolation.
- DedSec, `runtime/src/xbch_parser.cpp`: independent XDAT/XBCH/FSSM reader.
- Rebox, `docs/anyps5.md`: FSSM compute header offsets and the console
  descriptor model (T#/V#/S# shadow heaps, user SGPR packing).
- Mesa `aco_opcodes.py` (gfx10 column) as carried by VIctory's `opcodes.rs`:
  the opcode numbering used to diff our tables.
