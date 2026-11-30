; image_store_by2/by4 write two or four horizontal elements from consecutive
; registers, one component each. Hand-encoded because the toolchain has no
; mnemonic: the MIMG opcode sits in bits 25..18, so the image_store word
; 0xF0200108 (opcode 8) becomes 0xF14C0108 for by4 (83) and 0xF1480108 for by2
; (82). The address pair (v5, v6) must not overlap the data registers.
; Both stores are read back with the matching load form.
.text
.globl imagestoreby
imagestoreby:
  v_mov_b32 v5, 0
  v_mov_b32 v6, 0
  v_mov_b32 v1, 11
  v_mov_b32 v2, 22
  v_mov_b32 v3, 33
  v_mov_b32 v4, 44
  .long 0xF14C0108
  .long 0x00000105
  .long 0xF10C0108
  .long 0x00000805
  v_mov_b32 v6, 1
  v_mov_b32 v1, 55
  v_mov_b32 v2, 66
  .long 0xF1480108
  .long 0x00000105
  .long 0xF1080108
  .long 0x00000C05
  v_mov_b32 v20, 0
  global_store_dword v20, v8, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v9, s[0:1]
  v_mov_b32 v22, 8
  global_store_dword v22, v10, s[0:1]
  v_mov_b32 v23, 12
  global_store_dword v23, v11, s[0:1]
  v_mov_b32 v24, 16
  global_store_dword v24, v12, s[0:1]
  v_mov_b32 v25, 20
  global_store_dword v25, v13, s[0:1]
  s_endpgm
