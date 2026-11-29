; Typed buffer stores convert f32 registers into the destination format and
; pack the fields. Dword 0 receives 8_8_8_8_UNORM twice - the second store is a
; partial xy store that must keep the z and w fields - dword 1 a 16_16_FLOAT
; pair, and dwords 2..3 a 16_16_16_16_UNORM element.
.text
.globl tbufferstore
tbufferstore:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 1.0
  v_mov_b32 v2, 0.25
  v_mov_b32 v3, 0.75
  v_mov_b32 v4, 0.0
  .long 0xE9C70000
  .long 0x80000100
  v_mov_b32 v1, 0.5
  v_mov_b32 v2, 1.0
  .long 0xE9C50000
  .long 0x80000100
  v_mov_b32 v1, 2.0
  v_mov_b32 v2, 3.5
  v_mov_b32 v5, 4
  .long 0xE8ED0000
  .long 0x80000105
  v_mov_b32 v1, 1.0
  v_mov_b32 v2, 0.5
  v_mov_b32 v3, 0.25
  v_mov_b32 v4, 0.0
  v_mov_b32 v5, 8
  .long 0xEA0F0000
  .long 0x80000105
  v_mov_b32 v6, 0
  buffer_load_dword v7, v6, s[0:3], 0 offen
  v_mov_b32 v8, 0
  global_store_dword v8, v7, s[0:1]
  v_mov_b32 v6, 4
  buffer_load_dword v7, v6, s[0:3], 0 offen
  v_mov_b32 v8, 4
  global_store_dword v8, v7, s[0:1]
  v_mov_b32 v6, 8
  buffer_load_dword v7, v6, s[0:3], 0 offen
  v_mov_b32 v8, 8
  global_store_dword v8, v7, s[0:1]
  v_mov_b32 v6, 12
  buffer_load_dword v7, v6, s[0:3], 0 offen
  v_mov_b32 v8, 12
  global_store_dword v8, v7, s[0:1]
  s_endpgm
