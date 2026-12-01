; Scalar user data: s0..s3 hold the pushed 48-bit block, and the four stored
; words are arithmetic on them, so a wrong or missing push shows up in the result
; rather than hiding behind a zero that any default would produce.
;   dword 0: s0 + s1
;   dword 1: s0 * s2
;   dword 2: s2 - s0
;   dword 3: s3
.text
.globl userdatavalues
userdatavalues:
  v_mov_b32 v1, s0
  v_add_nc_u32 v1, v1, s1
  v_mov_b32 v2, s0
  v_mul_lo_u32 v2, v2, s2
  v_mov_b32 v3, s2
  v_sub_nc_u32 v3, v3, s0
  v_mov_b32 v4, s3
  v_mov_b32 v10, 0
  global_store_dword v10, v1, s[0:1]
  v_mov_b32 v11, 4
  global_store_dword v11, v2, s[0:1]
  v_mov_b32 v12, 8
  global_store_dword v12, v3, s[0:1]
  v_mov_b32 v13, 12
  global_store_dword v13, v4, s[0:1]
  s_endpgm
