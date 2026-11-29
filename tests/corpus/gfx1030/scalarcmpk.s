; s_cmpk compares a scalar register with a 16-bit immediate and sets SCC. The
; probes cover the unsigned and signed orders, equality, and the sign extension
; of a negative immediate.
.text
.globl scalarcmpk
scalarcmpk:
  s_mov_b32 s0, 7
  ; 7 < 10 unsigned -> true
  s_cmpk_lt_u32 s0, 10
  s_cbranch_scc0 L1
  v_mov_b32 v1, 111
  s_branch D1
L1:
  v_mov_b32 v1, 0
D1:
  ; 7 > 10 signed -> false
  s_cmpk_gt_i32 s0, 10
  s_cbranch_scc1 L2
  v_mov_b32 v2, 222
  s_branch D2
L2:
  v_mov_b32 v2, 0
D2:
  ; 7 == 7 -> true
  s_cmpk_eq_i32 s0, 7
  s_cbranch_scc0 L3
  v_mov_b32 v3, 333
  s_branch D3
L3:
  v_mov_b32 v3, 0
D3:
  ; 7 < -1 signed, so the immediate must be sign-extended -> false
  s_cmpk_lt_i32 s0, -1
  s_cbranch_scc0 L4
  v_mov_b32 v4, 444
  s_branch D4
L4:
  v_mov_b32 v4, 0
D4:
  ; 7 < 65535 unsigned -> true
  s_cmpk_lt_u32 s0, 65535
  s_cbranch_scc0 L5
  v_mov_b32 v5, 555
  s_branch D5
L5:
  v_mov_b32 v5, 0
D5:
  v_mov_b32 v6, 0
  global_store_dword v6, v1, s[0:1]
  v_mov_b32 v6, 4
  global_store_dword v6, v2, s[0:1]
  v_mov_b32 v6, 8
  global_store_dword v6, v3, s[0:1]
  v_mov_b32 v6, 12
  global_store_dword v6, v4, s[0:1]
  v_mov_b32 v6, 16
  global_store_dword v6, v5, s[0:1]
  s_endpgm
