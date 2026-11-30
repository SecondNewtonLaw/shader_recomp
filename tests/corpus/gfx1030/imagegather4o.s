; image_gather4_o gathers the 2x2 footprint at (0.125, 0.125) shifted by the
; user offset (1, 0), so it reads the texels at (1,0)..(2,1); a plain gather
; beside it reads (0,0)..(1,1). Both footprints are stored, so a dropped offset
; shows up as two identical groups.
.text
.globl imagegather4o
imagegather4o:
  v_mov_b32 v4, 1
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.125
  image_gather4_o v[0:3], v[4:6], s[0:7], s[8:11] dmask:0x1 dim:2d
  v_mov_b32 v7, 0.125
  v_mov_b32 v8, 0.125
  image_gather4 v[4:7], v[7:8], s[0:7], s[8:11] dmask:0x1 dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v1, s[0:1]
  v_mov_b32 v22, 8
  global_store_dword v22, v2, s[0:1]
  v_mov_b32 v23, 12
  global_store_dword v23, v3, s[0:1]
  v_mov_b32 v24, 16
  global_store_dword v24, v4, s[0:1]
  v_mov_b32 v25, 20
  global_store_dword v25, v5, s[0:1]
  v_mov_b32 v26, 24
  global_store_dword v26, v6, s[0:1]
  v_mov_b32 v27, 28
  global_store_dword v27, v7, s[0:1]
  s_endpgm
