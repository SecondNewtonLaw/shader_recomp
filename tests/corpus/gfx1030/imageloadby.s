; ByN image loads, hand-encoded because llvm-mc has no mnemonic for them: the
; MIMG opcode sits in bits 25..18 of the first word, so the image_load word
; 0xF0000108 becomes 0xF10C0108 for by4 (opcode 67) and 0xF1080108 for by2 (66).
; Each reads N horizontal elements from the base coordinate, one register each:
; the harness storage image holds 1, 2, 3, 4 in its red channel along row 0.
.text
.globl imageloadby
imageloadby:
  v_mov_b32 v4, 0
  v_mov_b32 v5, 0
  .long 0xF10C0108
  .long 0x00000004
  v_mov_b32 v6, 1
  v_mov_b32 v7, 0
  .long 0xF1080108
  .long 0x00000806
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v1, s[0:1]
  v_mov_b32 v22, 8
  global_store_dword v22, v2, s[0:1]
  v_mov_b32 v23, 12
  global_store_dword v23, v3, s[0:1]
  v_mov_b32 v24, 16
  global_store_dword v24, v8, s[0:1]
  v_mov_b32 v25, 20
  global_store_dword v25, v9, s[0:1]
  s_endpgm
