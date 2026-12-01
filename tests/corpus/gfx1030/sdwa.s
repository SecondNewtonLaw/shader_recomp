; SDWA: v_cvt_f32_u32_sdwa reads the high word of v0 and converts it. v0 holds
; 0x12345678, so the selected word is 0x1234 = 4660 and the stored float must be
; 4660.0. The instruction is eight bytes: word0 carries the destination and the
; 0xf9 marker, the second word carries the source register and the selectors.
.text
.globl sdwa
sdwa:
  v_mov_b32 v0, 0x12345678
  v_cvt_f32_u32_sdwa v1, v0 dst_sel:DWORD dst_unused:UNUSED_PAD src0_sel:WORD_1
  v_mov_b32 v10, 0
  global_store_dword v10, v1, s[0:1]
  s_endpgm
