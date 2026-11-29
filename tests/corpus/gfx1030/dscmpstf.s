; Float compare-store: LDS[0] starts at 1.0. The first compare (1.0 against the
; word) matches, so 2.0 is stored and the old 1.0 is returned; the second
; compare (5.0) does not match, so the word stays 2.0.
.text
.globl dscmpstf
dscmpstf:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 1.0
  ds_write_b32 v0, v1
  v_mov_b32 v2, 1.0
  v_mov_b32 v3, 2.0
  ds_cmpst_rtn_f32 v4, v0, v2, v3
  v_mov_b32 v5, 5.0
  v_mov_b32 v6, 7.0
  ds_cmpst_f32 v0, v5, v6
  ds_read_b32 v7, v0
  v_mov_b32 v8, 0
  global_store_dword v8, v4, s[0:1]
  v_mov_b32 v9, 4
  global_store_dword v9, v7, s[0:1]
  s_endpgm
