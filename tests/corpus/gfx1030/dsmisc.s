; ds_wrap_rtn_b32 and ds_condxchg32_rtn_b64 on a seeded LDS, plus the high-half
; lane count. Dwords 0..8 hold: wrap returns 10 and leaves 6; a wrap that would
; go negative returns 3 and leaves 103; the conditional exchange keeps the word
; whose data MSB is clear and replaces the one whose MSB is set, returning the
; previous pair; mbcnt_hi of the full mask plus 5 is 5 in a one-wave model.
.text
.globl dsmisc
dsmisc:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 10
  ds_write_b32 v0, v1
  v_mov_b32 v2, 4
  v_mov_b32 v3, 100
  ds_wrap_rtn_b32 v4, v0, v2, v3
  ds_read_b32 v5, v0
  v_mov_b32 v6, 3
  ds_write_b32 v0, v6
  v_mov_b32 v7, 5
  ds_wrap_rtn_b32 v8, v0, v7, v3
  ds_read_b32 v9, v0
  v_mov_b32 v10, 8
  v_mov_b32 v11, 0x11111111
  v_mov_b32 v12, 0x22222222
  ds_write_b64 v10, v[11:12]
  v_mov_b32 v13, 0x80000005
  v_mov_b32 v14, 0x00000006
  ds_condxchg32_rtn_b64 v[15:16], v10, v[13:14]
  ds_read_b64 v[17:18], v10
  v_mbcnt_hi_u32_b32 v19, -1, 5
  v_mov_b32 v20, 0
  global_store_dword v20, v4, s[0:1]
  v_mov_b32 v20, 4
  global_store_dword v20, v5, s[0:1]
  v_mov_b32 v20, 8
  global_store_dword v20, v8, s[0:1]
  v_mov_b32 v20, 12
  global_store_dword v20, v9, s[0:1]
  v_mov_b32 v20, 16
  global_store_dword v20, v15, s[0:1]
  v_mov_b32 v20, 20
  global_store_dword v20, v16, s[0:1]
  v_mov_b32 v20, 24
  global_store_dword v20, v17, s[0:1]
  v_mov_b32 v20, 28
  global_store_dword v20, v18, s[0:1]
  v_mov_b32 v20, 32
  global_store_dword v20, v19, s[0:1]
  s_endpgm
