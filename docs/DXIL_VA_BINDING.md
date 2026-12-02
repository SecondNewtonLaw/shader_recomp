# The VA-to-handle binding

A console shader stores through raw GPU virtual addresses (`xbox.global_store_dword`
and `_x4`, both `_with_cache`). No `dx.op` store takes an address, so the store has to
be rewritten against a table the layer maintains. This file records the contract the
layer gave and the shapes the compiler has to emit, measured from the kit's `dxc`
rather than guessed.

## Binding (fixed by the layer)

| What | Where | Notes |
|---|---|---|
| Table | SRV, `space 15`, `t0` | one descriptor in a table, typed `R32G32B32A32_UINT`, `NumElements` 4097 |
| UAVs | `space 15`, `u0 ... u4095` | one contiguous range, typed `R32_UINT` (`BUFFER`, stride 0, `NumElements = bytes / 4`) |
| Root parameters | appended at `N` and `N+1` | `N` is the title's own parameter count; carried in `ContainerOptions`, never hardcoded |

Handles are created with `createHandleFromBinding` (opcode 217, SM 6.6), not the
legacy `createHandle`:

```llvm
%hTable = call %dx.types.Handle @dx.op.createHandleFromBinding(
              i32 217, %dx.types.ResBind { i32 0, i32 0, i32 15, i8 0 }, i32 0, i1 false)
%hUav   = call %dx.types.Handle @dx.op.createHandleFromBinding(
              i32 217, %dx.types.ResBind { i32 0, i32 4095, i32 15, i8 1 }, i32 %uavSlot, i1 true)
```

`ResBind` is `{ i32 lower, i32 upper, i32 space, i8 class }` with class 0 = SRV and
class 1 = UAV. The index is non-uniform for the UAV because it comes from the table.

## Table layout

One element is one 16-byte `uint4`, so RGBA32_UINT makes an entry a single load:

```
element 0    header  { u32 count, u32 version = 1, u32 reserved0, u32 reserved1 }
element 1+i  entry i { u32 baseVaLo, u32 baseVaHi, u32 sizeBytes, u32 uavSlot }
```

4096 entries of 16 bytes is 64 KiB, and with the header element the buffer is 65,552
bytes. Live entries are dense and sorted ascending by 64-bit `baseVa`; `[count, 4096)`
are zero. Lookup: binary search the 64-bit key in `[0, count)`, accept iff
`sizeBytes != 0 && (va - baseVa) < sizeBytes`. Twelve steps at 4096.

## Store rewrite

```llvm
%v  = call %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32 68, %dx.types.Handle %hTable, i32 (1 + i), i32 0)
%lo = extractvalue %dx.types.ResRet.i32 %v, 0     ; and 1, 2, 3 for baseVaHi, size, slot
```

Both `bufferLoad.i32` (68) and `rawBufferLoad.i32` (139) return
`%dx.types.ResRet.i32 = type { i32, i32, i32, i32, i32 }` — five fields, the last being
the status. The typed form was chosen for element addressing: one load per entry, no
byte arithmetic.

`va` is 4-byte aligned, so the store's dword index is `(va - baseVa) >> 2`. The store is
`dx.op.bufferStore.i32` (69), not a raw store: **this runtime removes the device when a
raw UAV view (`Format UNKNOWN`) is created**, with or without the debug layer, so the
UAV range is typed `R32_UINT` and addressed in elements.

```llvm
call void @dx.op.bufferStore.i32(i32 69, %dx.types.Handle %h, i32 %index, i32 undef,
                                 i32 %value, i32 %value, i32 %value, i32 %value, i8 15)
```

dxc replicates the value into all four components and writes mask 15 even for a single
dword; the harness result is exactly one dword per store, so that shape is kept. The x4
form is four stores at `index + 0..3`. No fence or barrier is emitted: the title's own
UAV barriers order the write.

The resource metadata names the element type `%class.RWBuffer<unsigned int>`.

The miss path is a branch: the store is skipped when no entry covers the address, so
the block splits and the continuation becomes a new block.

## The reference dxc emits (`store_ref.ll`, cs_6_6)

dxc's own end-to-end version of this rewrite, which is what the pass has to match:

```llvm
%1  = call %dx.types.Handle @dx.op.createHandleFromBinding(i32 217, %dx.types.ResBind { i32 0, i32 0, i32 15, i8 0 }, i32 0, i1 false)
%2  = call %dx.types.Handle @dx.op.annotateHandle(i32 216, %dx.types.Handle %1, %dx.types.ResourceProperties { i32 10, i32 1029 })
%3  = call %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32 68, %dx.types.Handle %2, i32 0, i32 undef)   ; header
...
%14 = call %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32 68, %dx.types.Handle %13, i32 %12, i32 undef) ; 1+mid
...
%30 = call %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32 68, %dx.types.Handle %13, i32 %24, i32 undef) ; candidate at lo
%41 = call %dx.types.Handle @dx.op.createHandleFromBinding(i32 217, %dx.types.ResBind { i32 0, i32 4095, i32 15, i8 1 }, i32 %40, i1 true)
call void @dx.op.rawBufferStore.i32(i32 140, %dx.types.Handle %42, i32 %34, i32 undef, i32 -559038737, i32 undef, i32 undef, i32 undef, i8 1, i32 4)
```

The details that are easy to get wrong, all of them dxc's:

- the table handle is created **once, at function entry**, and reused by every load; the UAV
  handle is created **after** the entry lookup, with `nonUniformIndex = true`;
- the header load uses index 0 and `elementOffset = undef` (0 is read the same way, but
  matching dxc keeps a diff honest);
- the candidate is loaded at index `lo`, not at `1 + (lo - 1)` recomputed;
- miss and out-of-range branch to a **shared exit block**; dxc never masks the store;
- store index is the byte offset, mask `1`, alignment `4`; the x4 form is four stores at
  `+0/+4/+8/+12`, each mask `1` — not one store with mask 15;
- the 64-bit comparison is two `icmp`s over the dwords (hi, then lo), not an `i64` compare.
- dxc also inserts `dx.op.annotateHandle` (216) with `%dx.types.ResourceProperties`
  after each `createHandleFromBinding`.

## Renumbering: where a new value moves what

The rewriter has two adders and both had to answer "which references move when I add a
value", and the answer differs by where the value lands in the module's value order
(globals, then functions, then constants, then instructions):

- **a constant** is appended below the instruction region, so every reference from an
  instruction to a constant, a global or a function grows by one - and every reference
  to another instruction does not, because both ends move together;
- **a function declaration** is appended below the *constants*, so references to
  functions and globals grow by one, while references to constants and instructions do
  not. This is the opposite of the constant case and it is easy to get backwards.

Relative index alone distinguishes the three regions only if the constant count is
known: an instruction's target index `i - distance` is negative for both constants and
module values, and the boundary between them is `-constantCount`.

## Acceptance, measured by the layer

`apps/vastore` on WARP, with the debug layer and with GPU-based validation plus DRED:

```
offset 0x10         = 0xDEADBEEF      ; the covered store
offset 0x20 .. 0x2C = 1, 2, 3, 4      ; the x4 form
offset 0x100        = 0               ; a store outside baseVa + sizeBytes
```

## What is implemented

Nothing of the pass itself yet. `SR-DXIL-032` still refuses the store, and it names
the call; every `xbox.*` memory intrinsic is refused the same way, loads included,
because the PC validator knows none of them. What exists is the rewriter the pass
needs: `Rewrite.cpp` reads every record, re-emits them, and inserts instructions with
the value numbering shifted (`--rewrite`, `--insert-probe`), both verified by
`dxil.dll`.

The next pieces, in order: named-struct and `extractvalue` support, the search, then
the block split for the miss path.

## The aggregate path is stuck on a validator cast failure

Emitting an `extractvalue` makes `dxil.dll` throw instead of refusing, and the kit's own
`dxc -dumpbin` on the same container reproduces it as
`Internal Compiler Error - Cast of incompatible type`. What has been ruled out:

- the call on its own is fine: without the `extractvalue` the module parses and is
  refused politely with a type mismatch;
- the callee is declared as `%dx.types.fouri32 (i32, i1)` and the extractvalue record is
  `[operand, 0]`, which is the format's shape;
- the operand resolves to the call result under the numbering, not off by one;
- `%dx.types.fouri32` is a four-field named struct, defined before the function body and
  counted in `NUMENTRY`;
- the metadata block matches a signing module's record-for-record (37 records);
- dxc's own module with the same construct round-trips through the rewriter and signs,
  so the container and the rewriter are not the cause.

The reference modules are `ballot.ll`/`ballot.dxil` and `probe.ll` from the layer's
fixture directory (`F:\Temp\va_fixture`). The next experiment is to insert an
`extractvalue` into `ballot.dxil` through the rewriter: if that signs, the encoding is
right and the fault is in the emitter; if it also throws, the encoding is wrong.
