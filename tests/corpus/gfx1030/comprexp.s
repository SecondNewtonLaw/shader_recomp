; A fragment stage that exports one compressed (packed f16) MRT. The encoding pairs
; registers by channel: byte 0 is the register for channels 0-1, byte 1 for
; channels 2-3. Measured with `exp mrt0 v0, v1, v2, v3 compr`, which encodes v0 and
; v2 and ignores operands 1 and 3.
;   v0 = (1.0h low, 0.0h high) = 0x00003c00   -> channels 0, 1
;   v1 = (0.0h low, 1.0h high) = 0x3c000000   -> channels 2, 3
;   exp mrt0 v0, v0, v1, v1 compr  ->  rgba = (1, 0, 0, 1), red
.text
.globl comprexp
comprexp:
  v_mov_b32 v0, 0x00003c00
  v_mov_b32 v1, 0x3c000000
  exp mrt0 v0, v0, v1, v1 compr
  s_endpgm
