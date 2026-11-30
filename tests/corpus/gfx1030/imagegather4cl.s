; The clamped gathers: `_cl` bounds the level the implementation derives, and a
; compute invocation derives level zero, so each reads its footprint at level 0.
; The four forms cover the clamp alone, the clamp with an offset, the clamp with
; a depth reference, and both.
.text
.globl imagegather4cl
imagegather4cl:
  ; clamp alone: footprint at (0,0) -> 5 6 2 1
  v_mov_b32 v16, 0.125
  v_mov_b32 v17, 0.125
  v_mov_b32 v18, 3.0
  image_gather4_cl v[0:3], v[16:18], s[0:7], s[8:11] dmask:0x1 dim:2d
  ; clamp with an offset of (1,0): footprint at (1,0) -> 6 7 3 2
  v_mov_b32 v20, 1
  v_mov_b32 v21, 0.125
  v_mov_b32 v22, 0.125
  v_mov_b32 v23, 3.0
  image_gather4_cl_o v[4:7], v[20:23], s[0:7], s[8:11] dmask:0x1 dim:2d
  ; clamp with a depth reference below the surface -> 1.0 1.0 1.0 1.0
  v_mov_b32 v24, 0.125
  v_mov_b32 v25, 0.125
  v_mov_b32 v26, 0.4
  v_mov_b32 v27, 3.0
  image_gather4_c_cl v[8:11], v[24:27], s[0:7], s[8:11] dmask:0x1 dim:2d
  ; clamp, offset (1,0) and a reference above the surface -> 0 0 0 0
  v_mov_b32 v28, 1
  v_mov_b32 v29, 0.125
  v_mov_b32 v30, 0.125
  v_mov_b32 v31, 0.6
  v_mov_b32 v32, 3.0
  image_gather4_c_cl_o v[12:15], v[28:32], s[0:7], s[8:11] dmask:0x1 dim:2d
  v_mov_b32 v40, 0
  global_store_dword v40, v0, s[0:1]
  v_mov_b32 v41, 4
  global_store_dword v41, v1, s[0:1]
  v_mov_b32 v42, 8
  global_store_dword v42, v2, s[0:1]
  v_mov_b32 v43, 12
  global_store_dword v43, v3, s[0:1]
  v_mov_b32 v44, 16
  global_store_dword v44, v4, s[0:1]
  v_mov_b32 v45, 20
  global_store_dword v45, v5, s[0:1]
  v_mov_b32 v46, 24
  global_store_dword v46, v6, s[0:1]
  v_mov_b32 v47, 28
  global_store_dword v47, v7, s[0:1]
  v_mov_b32 v48, 32
  global_store_dword v48, v8, s[0:1]
  v_mov_b32 v49, 36
  global_store_dword v49, v9, s[0:1]
  v_mov_b32 v50, 40
  global_store_dword v50, v10, s[0:1]
  v_mov_b32 v51, 44
  global_store_dword v51, v11, s[0:1]
  v_mov_b32 v52, 48
  global_store_dword v52, v12, s[0:1]
  v_mov_b32 v53, 52
  global_store_dword v53, v13, s[0:1]
  v_mov_b32 v54, 56
  global_store_dword v54, v14, s[0:1]
  v_mov_b32 v55, 60
  global_store_dword v55, v15, s[0:1]
  s_endpgm

