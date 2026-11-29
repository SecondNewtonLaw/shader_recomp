; The rest of gfx1030's FLAT table is written with the global_* spellings, and
; the test ABI treats the vector address as a byte offset into the buffer.
; This exercises the forms whose width is not a plain dword: a byte load and
; store (which merge into the dword that holds them), an unsigned short load,
; the dwordx2, dwordx3 and dwordx4 runs, and the d16 pair (a load that keeps
; the destination's high half, a store that replaces it).
;
; Bytes 0..7   dwordx2 store 0xAABBCCDD, 0x11223344
; Byte  9      byte store 0x7F  (dword 2 becomes 0x00007F00)
; Bytes 16..31 dwordx4 store 0x10101010, 0x20202020, 0x30303030, 0x40404040
; Bytes 30..31 short_d16_hi store 0xBEEF (dword 7 becomes 0xBEEF4040)
; Bytes 32..   the results, which the run prints
.text
.globl globalnarrow
globalnarrow:
  v_mov_b32 v30, 0
  v_mov_b32 v1, 0xAABBCCDD
  v_mov_b32 v2, 0x11223344
  global_store_dwordx2 v30, v[1:2], s[0:1]
  v_mov_b32 v3, 0x7F
  global_store_byte v30, v3, s[0:1] offset:9
  global_load_dwordx2 v[4:5], v30, s[0:1]
  global_load_ubyte v6, v30, s[0:1] offset:9
  global_load_ushort v7, v30, s[0:1] offset:2
  v_mov_b32 v8, 0x10101010
  v_mov_b32 v9, 0x20202020
  v_mov_b32 v10, 0x30303030
  v_mov_b32 v11, 0x40404040
  v_mov_b32 v12, 16
  global_store_dwordx4 v12, v[8:11], s[0:1]
  global_load_dwordx3 v[13:15], v12, s[0:1]
  v_mov_b32 v16, 0xDEAD0000
  global_load_short_d16 v16, v30, s[0:1] offset:2
  v_mov_b32 v17, 0xBEEFCAFE
  v_mov_b32 v18, 30
  global_store_short_d16_hi v18, v17, s[0:1]
  global_load_dword v19, v18, s[0:1] offset:-2
  v_mov_b32 v20, 32
  global_store_dword v20, v4, s[0:1]
  v_mov_b32 v20, 36
  global_store_dword v20, v5, s[0:1]
  v_mov_b32 v20, 40
  global_store_dword v20, v6, s[0:1]
  v_mov_b32 v20, 44
  global_store_dword v20, v7, s[0:1]
  v_mov_b32 v20, 48
  global_store_dword v20, v13, s[0:1]
  v_mov_b32 v20, 52
  global_store_dword v20, v14, s[0:1]
  v_mov_b32 v20, 56
  global_store_dword v20, v15, s[0:1]
  v_mov_b32 v20, 60
  global_store_dword v20, v16, s[0:1]
  v_mov_b32 v20, 64
  global_store_dword v20, v19, s[0:1]
  s_endpgm
