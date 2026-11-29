; A typed MUBUF load takes its format from the V# descriptor, which the model
; does not decode yet: the lift must refuse it by name rather than guess a
; layout.
.text
.globl mubufatomic
mubufatomic:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 1
  buffer_load_format_x v1, v0, s[0:3], 0 offen
  s_endpgm
