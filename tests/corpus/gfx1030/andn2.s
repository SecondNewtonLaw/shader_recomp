; s_andn2_b64: SOP2 21 on RDNA2 is D = S0 & ~S1, distinct from the later
; generation's and_not1. With 0xff00ff00 & ~0x0f0f0f0f the low word is
; 0xf000f000 and the high word is 0.
;
; The operation is 64-bit, so the module declares Int64 and a device that lacks it
; (the software device here) skips the dispatch; the translation and the model are
; what this fixture checks.
.text
.globl andn2
andn2:
  s_mov_b32 s0, 0xFF00FF00
  s_mov_b32 s1, 0
  s_mov_b32 s2, 0x0F0F0F0F
  s_mov_b32 s3, 0
  s_andn2_b64 s[4:5], s[0:1], s[2:3]
  v_mov_b32 v6, s4
  v_mov_b32 v7, s5
  v_mov_b32 v10, 0
  global_store_dword v10, v6, s[0:1]
  v_mov_b32 v11, 4
  global_store_dword v11, v7, s[0:1]
  s_endpgm
