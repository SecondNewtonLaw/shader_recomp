; Workgroup barrier: every lane writes its value to its own LDS word, then
; barriers, then reads the word of the lane next to it. Dword i is 100 + (i^1).
.text
.globl dsbarrier
dsbarrier:
  v_mbcnt_lo_u32_b32 v0, -1, 0
  v_mov_b32 v5, 100
  v_add_nc_u32 v1, v0, v5
  v_lshlrev_b32 v2, 2, v0
  ds_write_b32 v2, v1
  s_barrier
  v_xor_b32 v3, v0, 1
  v_lshlrev_b32 v3, 2, v3
  ds_read_b32 v4, v3
  v_lshlrev_b32 v6, 2, v0
  global_store_dword v6, v4, s[0:1]
  s_endpgm
