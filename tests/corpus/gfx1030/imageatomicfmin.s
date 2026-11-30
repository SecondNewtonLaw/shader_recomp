; Float image atomics: the surface is R32_SFLOAT (--image-format r32f) and its
; texel (0,0) starts at 2.0. A dispatch runs a whole workgroup on the same texel,
; so the fixture asks for values whose outcome does not depend on the lane order:
; a min of 2.5 leaves 2.0 (every lane reads 2.0 back, which is stored), a max of
; 4.0 raises it to 4.0, and a min of 3.0 then lowers it to 3.0 - so the final
; texel is 3.0 only if the max really wrote 4.0, and 2.0 if it did not.
.text
.globl imageatomicfmin
imageatomicfmin:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 0
  v_mov_b32 v3, 2.5
  image_atomic_fmin v3, v[0:1], s[0:7] dmask:0x1 dim:2d
  v_mov_b32 v5, 4.0
  image_atomic_fmax v5, v[0:1], s[0:7] dmask:0x1 dim:2d
  v_mov_b32 v8, 3.0
  image_atomic_fmin v8, v[0:1], s[0:7] dmask:0x1 dim:2d
  v_mov_b32 v10, 0
  global_store_dword v10, v3, s[0:1]
  s_endpgm
