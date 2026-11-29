; Float buffer atomics over two contended words: every lane offers float(lane+1),
; so fmax over a word seeded to 0.0 must end at 32.0 and fmin over a word seeded
; to 1000.0 must end at 1.0. Both are independent of lane order.
.text
.globl fatomicops
fatomicops:
  v_mbcnt_lo_u32_b32 v0, -1, 0
  v_add_nc_u32 v1, 1, v0
  v_cvt_f32_u32 v2, v1
  v_mov_b32 v3, 0
  buffer_atomic_fmax v2, v3, s[0:3], s4 offen
  v_cvt_f32_u32 v4, v1
  v_mov_b32 v5, 4
  buffer_atomic_fmin v4, v5, s[0:3], s4 offen
  v_mov_b32 v6, 0
  buffer_load_dword v7, v6, s[0:3], s4 offen
  v_mov_b32 v8, 4
  buffer_load_dword v9, v8, s[0:3], s4 offen
  v_mov_b32 v10, 0
  global_store_dword v10, v7, s[0:1]
  v_mov_b32 v10, 4
  global_store_dword v10, v9, s[0:1]
  s_endpgm
