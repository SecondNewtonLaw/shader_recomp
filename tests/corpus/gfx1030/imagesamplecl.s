; image_sample_cl carries a level clamp in its third address dword. The clamp
; bounds a level the implementation derives, and a compute invocation derives
; level zero, so the sample reads the texel at the origin exactly as a plain
; sample does; a stage that derives a level would need the clamp, and there the
; form is refused.
.text
.globl imagesamplecl
imagesamplecl:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 1.0
  image_sample_cl v[0:3], v[4:6], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v10, 0
  global_store_dword v10, v0, s[0:1]
  s_endpgm
