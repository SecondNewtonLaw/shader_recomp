; d16 high-half typed buffer forms: the surface is 16_16_FLOAT (unified code
; 29 = number 1, data 13), so the low half of dword 0 is 2.0 (0x4000) and the
; high half is 3.5 (0x4300). buffer_load_format_d16_hi_x lifts component 0 into
; the high half of the destination and leaves the low half as it was, and
; buffer_store_format_d16_hi_x stores the high half of its source.
.text
.globl typedbufd16hi
typedbufd16hi:
  v_mov_b32 v0, 0
  v_mov_b32 v11, 0x43004000
  buffer_store_dword v11, v0, s[0:3], 0 offen
  ; the low half of v1 is 7, which the high-half load must not touch
  v_mov_b32 v1, 7
  buffer_load_format_d16_hi_x v1, v0, s[0:3], 0 offen
  v_mov_b32 v10, 4
  global_store_dword v10, v1, s[0:1]
  v_mov_b32 v2, 8
  buffer_store_format_d16_hi_x v1, v2, s[0:3], 0 offen
  buffer_load_dword v3, v2, s[0:3], 0 offen
  v_mov_b32 v10, 12
  global_store_dword v10, v3, s[0:1]
  s_endpgm
