; A float MUBUF atomic is decoded but not modelled (it needs the float-atomic
; extension): the lift must refuse it by name rather than mis-lift it.
.text
.globl mubufatomic
mubufatomic:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 1
  buffer_atomic_fmin v1, v0, s[0:3], 0 offen
  s_endpgm
