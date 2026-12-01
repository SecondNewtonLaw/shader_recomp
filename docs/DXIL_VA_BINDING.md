# The VA-to-handle binding

A console shader stores through raw GPU virtual addresses (`xbox.global_store_dword`
and `_x4`, both `_with_cache`). No `dx.op` store takes an address, so the store has to
be rewritten against a table the layer maintains. This file records the contract the
layer gave and the shapes the compiler has to emit, measured from the kit's `dxc`
rather than guessed.

## Binding (fixed by the layer)

| What | Where | Notes |
|---|---|---|
| Table | SRV, `space 15`, `t0` | one descriptor, format `R32_UINT`, 4096 entries |
| UAVs | `space 15`, `u0 ... u4095` | one contiguous range, 4096 whole-buffer UAVs |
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

```
dword 0..3   header  { u32 count, u32 version = 1, u32 reserved0, u32 reserved1 }
dword 4+4i   entry i { u32 baseVaLo, u32 baseVaHi, u32 sizeBytes, u32 uavSlot }
```

Live entries are dense and sorted ascending by 64-bit `baseVa`; `[count, 4096)` are
zero. Lookup: binary search the 64-bit key in `[0, count)`, accept iff
`sizeBytes != 0 && (va - baseVa) < sizeBytes`. Twelve steps at 4096.

## Store rewrite

```llvm
%entry = call %dx.types.ResRet.i32 @dx.op.bufferLoad.i32(i32 68, %dx.types.Handle %hTable, i32 %element, i32 undef)
%lo    = extractvalue %dx.types.ResRet.i32 %entry, 0
```

Both `bufferLoad.i32` (68) and `rawBufferLoad.i32` (139) return
`%dx.types.ResRet.i32 = type { i32, i32, i32, i32, i32 }`, which is why the pass needs
`extractvalue` either way; the typed form was chosen for element addressing.

`va` is 4-byte aligned, so the byte offset is `(u32)(va - baseVa)` and the x4 form
writes four contiguous dwords at `+0/+4/+8/+12`. The store itself is
`dx.op.rawBufferStore.i32` (140), whose record is
`[handle, index, elementOffset, v0..v3, i8 mask, i32 align]` — note the alignment is an
`i32` in SM 6.6, not the `i8` the older form used. No fence or barrier is emitted: the
title's own UAV barriers order the write.

The miss path is a branch: the store is skipped when no entry covers the address, so
the block splits and the continuation becomes a new block.

## What is implemented

Nothing of the pass itself yet. `SR-DXIL-032` still refuses the store, and it names
the call. What exists is the rewriter the pass needs: `Rewrite.cpp` reads every
record, re-emits them, and inserts instructions with the value numbering shifted
(`--rewrite`, `--insert-probe`), both verified by `dxil.dll`.

The next pieces, in order: named-struct and `extractvalue` support (the IR has the
types `dx.types.fouri32` and `dx.types.ResRet.i32` sketched), the search, then the
block split for the miss path.
