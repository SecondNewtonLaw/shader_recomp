; Depth-reference gather: the comparison sampler compares each gathered texel
; against the reference. SR.VkRun's D32 surface holds 0.5 at level 0, so a
; reference below it reports 1.0 for all four texels and one above it reports
; 0.0. Both gathers carry the user offset (1, 0).
.text
.globl imagegather4co
imagegather4co:
  v_mov_b32 v8, 1
  v_mov_b32 v9, 0.125
  v_mov_b32 v10, 0.125
  v_mov_b32 v11, 0.4
  image_gather4_c_o v[0:3], v[8:11], s[0:7], s[8:11] dmask:0x1 dim:2d
  v_mov_b32 v12, 1
  v_mov_b32 v13, 0.125
  v_mov_b32 v14, 0.125
  v_mov_b32 v15, 0.6
  image_gather4_c_o v[4:7], v[12:15], s[0:7], s[8:11] dmask:0x1 dim:2d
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
