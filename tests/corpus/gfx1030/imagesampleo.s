; image_sample_o takes its user offset from the first address dword: x in bits
; 0..7 and y in 8..15, each signed. The test image holds 1,2,3,... by texel, so
; sampling (0.125, 0.125) with offset (1, 0) must read texel (1,0) = 2.0 while
; the plain sample beside it stays at texel (0,0) = 1.0. The third sample puts
; 0xFF in the offset dword - x = -1, y = 0 - and asks for (0.375, 0.125), which
; must land back on texel (0,0) = 1.0; reading the field as unsigned would move
; it 255 texels the other way instead.
.text
.globl imagesampleo
imagesampleo:
  v_mov_b32 v4, 1
  v_mov_b32 v5, 0.125
  v_mov_b32 v6, 0.125
  image_sample_o v[0:3], v[4:6], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v7, 0.125
  v_mov_b32 v8, 0.125
  image_sample v[12:15], v[7:8], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v9, 0xFF
  v_mov_b32 v10, 0.375
  v_mov_b32 v11, 0.125
  image_sample_o v[16:19], v[9:11], s[0:7], s[8:11] dmask:0xf dim:2d
  v_mov_b32 v20, 0
  global_store_dword v20, v0, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v12, s[0:1]
  v_mov_b32 v22, 8
  global_store_dword v22, v16, s[0:1]
  s_endpgm
