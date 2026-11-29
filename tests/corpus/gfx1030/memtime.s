; s_memtime reads the 64-bit shader cycle counter. Two reads bracket one add;
; the low word of their difference is stored, so the value is small and
; monotonic in any run.
.text
.globl memtime
memtime:
  s_memtime s[0:1]
  v_mov_b32 v1, 7
  v_add_nc_u32 v2, v1, v1
  s_memtime s[2:3]
  s_sub_u32 s4, s2, s0
  v_mov_b32 v3, s4
  v_mov_b32 v5, 0
  global_store_dword v5, v3, s[0:1]
  s_endpgm
