; v_cmp_class_f32, with the encoding measured from the pack's own disassembly:
;   v_cmp_class_f32_e64 vcc_lo, v5, 0x204
;   [0x6a,0x00,0x88,0xd4, 0x05,0xff,0x01,0x00, 0x04,0x02,0x00,0x00]
; word0 carries the destination (vcc_lo) and opcode 136, word1 the value register
; and the literal marker, word2 the class mask. llvm-mc does not accept the
; mnemonic for this GPU, so the instruction is emitted as its measured words.
;
; The class bits are the AMD order: 0 signaling NaN, 1 quiet NaN, 2 -inf,
; 3 negative normal, 4 negative subnormal, 5 -0, 6 +0, 7 positive subnormal,
; 8 positive normal, 9 +inf. The pack's own mask 0x204 is both infinities.
; The result is observed through v_cndmask_b32, which selects on VCC.
;
;   dword 0: 1.5 is a positive normal (bit 8), mask 0x100 -> 1
;   dword 1: 1.5 against 0x080 (positive subnormal) -> 0
;   dword 2: -0.0 is bit 5, mask 0x020 -> 1
;   dword 3: 0x7fc00000 is a quiet NaN (bit 1), mask 0x002 -> 1
;   dword 4: +inf is bit 9, the pack's mask 0x204 -> 1
;   dword 5: 1.5 against the pack's mask 0x204 -> 0
;   dword 6: every class, mask 0x3ff, on 1.5 -> 1
.text
.globl classcmp
classcmp:
  v_mov_b32 v0, 1.5
  v_mov_b32 v1, -0.0
  v_mov_b32 v2, 0x7fc0
  v_lshlrev_b32 v2, 16, v2
  v_mov_b32 v3, 0x7f80
  v_lshlrev_b32 v3, 16, v3

  .long 0xd488006a
  .long 0x0001ff00
  .long 0x00000100
  v_cndmask_b32 v10, v0, v1

  .long 0xd488006a
  .long 0x0001ff00
  .long 0x00000080
  v_cndmask_b32 v11, v0, v1

  .long 0xd488006a
  .long 0x0001ff01
  .long 0x00000020
  v_cndmask_b32 v12, v0, v1

  .long 0xd488006a
  .long 0x0001ff02
  .long 0x00000002
  v_cndmask_b32 v13, v0, v1

  .long 0xd488006a
  .long 0x0001ff03
  .long 0x00000204
  v_cndmask_b32 v14, v0, v1

  .long 0xd488006a
  .long 0x0001ff00
  .long 0x00000204
  v_cndmask_b32 v15, v0, v1

  .long 0xd488006a
  .long 0x0001ff00
  .long 0x000003ff
  v_cndmask_b32 v16, v0, v1

  v_mov_b32 v20, 0
  global_store_dword v20, v10, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v11, s[0:1]
  v_mov_b32 v22, 8
  global_store_dword v22, v12, s[0:1]
  v_mov_b32 v23, 12
  global_store_dword v23, v13, s[0:1]
  v_mov_b32 v24, 16
  global_store_dword v24, v14, s[0:1]
  v_mov_b32 v25, 20
  global_store_dword v25, v15, s[0:1]
  v_mov_b32 v26, 24
  global_store_dword v26, v16, s[0:1]
  s_endpgm
