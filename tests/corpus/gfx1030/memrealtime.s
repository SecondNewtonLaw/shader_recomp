; s_memrealtime reads the 64-bit counter pair. SPIR-V has one clock, so the lift
; reads it twice and stores the difference of the low words: whatever the epoch
; and unit are, two reads in a straight line must differ by a small amount, and a
; wrong emission (a constant, or garbage) is not bounded that way.
.text
.globl memrealtime
memrealtime:
  s_memrealtime s[10:11]
  s_memrealtime s[12:13]
  s_sub_u32 s14, s12, s10
  v_mov_b32 v1, s14
  v_mov_b32 v10, 0
  global_store_dword v10, v1, s[0:1]
  s_endpgm
