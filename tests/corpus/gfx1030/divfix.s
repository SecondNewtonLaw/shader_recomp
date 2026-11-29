; v_div_fixup_f16 and v_div_fmas_f64. The half fixup is exercised on x/0, 0/0
; and inf/inf plus a finite quotient; the double fused step is 2*3+1 with VCC
; clear, so no 2^64 scaling.
.text
.globl divfix
divfix:
  ; 3.0 / 0 -> +inf
  v_mov_b32 v1, 0x4200
  v_mov_b32 v2, 0
  v_mov_b32 v3, 0x4200
  v_div_fixup_f16 v4, v1, v2, v3
  ; 0 / 0 -> NaN
  v_mov_b32 v5, 0
  v_div_fixup_f16 v6, v5, v2, v5
  ; 0 / inf with dividend inf -> NaN
  v_mov_b32 v7, 0x7C00
  v_div_fixup_f16 v8, v5, v7, v7
  ; 1.5 / 2, dividend 3 -> unchanged
  v_mov_b32 v9, 0x3E00
  v_mov_b32 v10, 0x4000
  v_mov_b32 v11, 0x4200
  v_div_fixup_f16 v12, v9, v10, v11
  ; 2.0 * 3.0 + 1.0 in double
  s_mov_b64 vcc, 0
  v_mov_b32 v13, 0
  v_mov_b32 v14, 0x40000000
  v_mov_b32 v15, 0
  v_mov_b32 v16, 0x40080000
  v_mov_b32 v17, 0
  v_mov_b32 v18, 0x3FF00000
  v_div_fmas_f64 v[19:20], v[13:14], v[15:16], v[17:18]
  v_mov_b32 v21, 0
  global_store_dword v21, v4, s[0:1]
  v_mov_b32 v21, 4
  global_store_dword v21, v6, s[0:1]
  v_mov_b32 v21, 8
  global_store_dword v21, v8, s[0:1]
  v_mov_b32 v21, 12
  global_store_dword v21, v12, s[0:1]
  v_mov_b32 v21, 16
  global_store_dword v21, v19, s[0:1]
  v_mov_b32 v21, 20
  global_store_dword v21, v20, s[0:1]
  s_endpgm
