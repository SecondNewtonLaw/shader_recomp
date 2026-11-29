; Forward permute: every lane sends its value (100 + lane) to the LDS word named
; by its byte address, and reads back the word at its own lane index. Lane L
; therefore receives what the lane that addressed slot L sent, which is lane
; L-1; lane 31 wraps to slot 0, so dword 0 is 131 and dword i is 99 + i.
.text
.globl dspermute
dspermute:
  v_mbcnt_lo_u32_b32 v0, -1, 0
  v_mov_b32 v5, 100
  v_add_nc_u32 v1, v0, v5
  v_mov_b32 v6, 1
  v_add_nc_u32 v2, v0, v6
  v_and_b32 v2, 31, v2
  v_lshlrev_b32 v2, 2, v2
  ds_permute_b32 v3, v2, v1
  v_lshlrev_b32 v4, 2, v0
  global_store_dword v4, v3, s[0:1]
  s_endpgm
