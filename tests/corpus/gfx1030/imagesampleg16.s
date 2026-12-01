; image_sample_d_g16 packs the gradient pair as two halves per dword: dx.xy in
; one dword and dy.xy in the next. A gradient of 0.5 texels per unit over the 4x4
; level 0 is LOD 1, so the sample reads a level-1 texel (red 101) exactly as the
; f32 spelling of the same sample does. The flag is dword0 bit 0, measured with
; the assembler at a fixed vdata and vaddr.
.text
.globl imagesampleg16
imagesampleg16:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  ; dx = (f16 0.5, f16 0), dy = (0, 0)
  v_mov_b32 v6, 0x00003800
  v_mov_b32 v7, 0
  image_sample_d_g16 v[0:3], v[4:7], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  s_endpgm
