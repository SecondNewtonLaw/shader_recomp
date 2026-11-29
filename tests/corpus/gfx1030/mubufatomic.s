; A MUBUF atomic is decoded but not modelled: the lift must refuse it by name
; rather than mis-lift it as a load or store.
.text
.globl mubufatomic
mubufatomic:
  v_mov_b32 v0, 0
  v_mov_b32 v1, 1
  buffer_atomic_add v1, v0, s[0:3], 0 offen
  s_endpgm
