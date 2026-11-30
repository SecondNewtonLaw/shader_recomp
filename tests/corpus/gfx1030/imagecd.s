; Coarse-derivative samples: the address block carries the gradient pair, so a
; gradient of 0.5 texels per unit over the 4x4 level 0 is LOD 1 and the sample
; reads a level-1 texel (red 101), while a zero gradient stays at level 0 (red
; 1). The `_g16` form packs each component pair into one dword as two halves,
; and the `_o` form puts a user offset in front of the coordinates.
.text
.globl imagecd
imagecd:
  ; image_sample_cd with the gradient pair (0.5, 0) then (0, 0)
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.5
  v_mov_b32 v7, 0
  v_mov_b32 v8, 0
  v_mov_b32 v9, 0
  image_sample_cd v[0:3], v[4:9], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v60, 0
  global_store_dword v60, v0, s[0:1]
  ; image_sample_cd_g16: the same gradient as packed halves, 0x3800 is f16 0.5
  v_mov_b32 v12, 0.125
  v_mov_b32 v13, 0.125
  v_mov_b32 v14, 0x00003800
  v_mov_b32 v15, 0
  image_sample_cd_g16 v[16:19], v[12:15], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v61, 4
  global_store_dword v61, v16, s[0:1]
  ; image_sample_cd with no gradient at all: the level stays at zero
  v_mov_b32 v24, 0.125
  v_mov_b32 v25, 0.125
  v_mov_b32 v26, 0
  v_mov_b32 v27, 0
  v_mov_b32 v28, 0
  v_mov_b32 v29, 0
  image_sample_cd v[32:35], v[24:29], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v62, 8
  global_store_dword v62, v32, s[0:1]
  ; image_sample_cd_o puts the packed user offset before the coordinates
  v_mov_b32 v40, 0
  v_mov_b32 v41, 0.125
  v_mov_b32 v42, 0.125
  v_mov_b32 v43, 0.5
  v_mov_b32 v44, 0
  v_mov_b32 v45, 0
  v_mov_b32 v46, 0
  image_sample_cd_o v[48:51], v[40:46], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v63, 12
  global_store_dword v63, v48, s[0:1]
  s_endpgm
