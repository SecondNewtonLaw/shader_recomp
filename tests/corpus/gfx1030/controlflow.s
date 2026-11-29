; Control flow, both paths in one dispatch. Two counted loops accumulate into a
; vector; each is followed by a uniform if/else on the loop bound's parity, so
; one dispatch exercises the taken and the not-taken branch.
;   n = 3: sum 0..2 = 3, odd  -> 3 + 1000   = 1003   (dword 0)
;   n = 4: sum 0..3 = 6, even -> 6 + 100    = 106    (dword 1)
.text
.globl controlflow
controlflow:
  v_mbcnt_lo_u32_b32 v0, -1, 0
  ; first loop: n = 3
  s_mov_b32 s0, 0
  s_mov_b32 s1, 3
  v_mov_b32 v1, 0
L1:
  s_cmp_lt_u32 s0, s1
  s_cbranch_scc0 D1
  v_add_nc_u32 v1, v1, s0
  s_add_u32 s0, s0, 1
  s_branch L1
D1:
  ; if (n & 1) v1 += 1000 else v1 += 100   -- 3 is odd
  s_and_b32 s2, s1, 1
  s_cmp_eq_u32 s2, 0
  s_cbranch_scc1 E1
  v_add_nc_u32 v1, v1, 1000
  s_branch M1
E1:
  v_add_nc_u32 v1, v1, 100
M1:
  ; second loop: n = 4
  s_mov_b32 s4, 0
  s_mov_b32 s5, 4
  v_mov_b32 v2, 0
L2:
  s_cmp_lt_u32 s4, s5
  s_cbranch_scc0 D2
  v_add_nc_u32 v2, v2, s4
  s_add_u32 s4, s4, 1
  s_branch L2
D2:
  ; 4 is even, so this takes the other branch
  s_and_b32 s6, s5, 1
  s_cmp_eq_u32 s6, 0
  s_cbranch_scc1 E2
  v_add_nc_u32 v2, v2, 1000
  s_branch M2
E2:
  v_add_nc_u32 v2, v2, 100
M2:
  ; both results are uniform, so every lane stores the same pair
  v_mov_b32 v5, 0
  global_store_dword v5, v1, s[0:1]
  v_mov_b32 v6, 4
  global_store_dword v6, v2, s[0:1]
  s_endpgm
