; Double compare-store: LDS[0..1] starts at 1.0. The compare matches, so 2.0 is
; stored and the old 1.0 is returned in a register pair.
.text
.globl dscmpstf64
dscmpstf64:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 0
  v_mov_b32 v2, 0x3FF00000
  ds_write_b64 v0, v[1:2]
  v_mov_b32 v4, 0
  v_mov_b32 v5, 0x3FF00000
  v_mov_b32 v6, 0
  v_mov_b32 v7, 0x40000000
  ds_cmpst_rtn_f64 v[9:10], v0, v[4:5], v[6:7]
  ds_read_b64 v[11:12], v0
  v_mov_b32 v13, 0
  global_store_dword v13, v9, s[0:1]
  v_mov_b32 v14, 4
  global_store_dword v14, v10, s[0:1]
  v_mov_b32 v15, 8
  global_store_dword v15, v11, s[0:1]
  v_mov_b32 v16, 12
  global_store_dword v16, v12, s[0:1]
  s_endpgm
