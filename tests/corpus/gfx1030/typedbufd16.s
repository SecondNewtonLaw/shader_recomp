; d16 typed buffer forms: the surface is 16_16_FLOAT (unified code 29 = number 1,
; data 13), so the two halves of dword 0 are 2.0 (0x4000) and 3.5 (0x4300).
; buffer_load_format_d16_xy packs them into one register, and
; buffer_store_format_d16_xy writes them back.
.text
.globl typedbufd16
typedbufd16:
  v_mov_b32 v0, 0
  buffer_load_format_d16_xy v1, v0, s[0:3], 0 offen
  v_mov_b32 v10, 0
  global_store_dword v10, v1, s[0:1]
  v_mov_b32 v2, 8
  buffer_store_format_d16_xy v1, v2, s[0:3], 0 offen
  buffer_load_format_d16_xy v3, v2, s[0:3], 0 offen
  v_mov_b32 v10, 4
  global_store_dword v10, v3, s[0:1]
  s_endpgm

