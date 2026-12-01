; image_msaa_load is an IMAGE_LOAD with the 2D_MSAA dimension: the address block
; is the coordinates and a fragment ID the lift leaves unused, and dmask 0xf asks
; for the four samples of the texel into v0..v3. The harness binds a 4x
; multisampled R32f surface cleared to 0.5; a copy cannot write one sample of a
; multisampled image, so the four words prove the sample reads rather than which
; sample each selected.
.text
.globl imagemsaa
imagemsaa:
  v_mov_b32 v4, 0
  v_mov_b32 v5, 0
  v_mov_b32 v6, 0
  image_msaa_load v[0:3], v[4:6], s[0:7] dmask:0xf dim:2d_msaa
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v1, s[0:1]
  v_mov_b32 v22, 8
  global_store_dword v22, v2, s[0:1]
  v_mov_b32 v23, 12
  global_store_dword v23, v3, s[0:1]
  s_endpgm
