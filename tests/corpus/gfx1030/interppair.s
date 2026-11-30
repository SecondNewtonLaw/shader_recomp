; Fragment stage fixture: read parameter 0 through the perspective pair instead
; of the flat move. v_interp_p1_f32 computes the barycentric term for the pixel
; and v_interp_p2_f32 adds the parameter centre, which is the interpolated value
; the fixed-function unit already produced; the lift reads that value once per
; instruction, so the pair must deliver what the triangle stage exported in red.
.text
.globl interppair
interppair:
  v_interp_p1_f32 v1, v0, attr0.x
  v_interp_p2_f32 v1, v1, attr0.x
  v_mov_b32 v2, 0
  v_mov_b32 v3, 0
  v_mov_b32 v4, 1.0
  exp mrt0 v1, v2, v3, v4
  s_endpgm
