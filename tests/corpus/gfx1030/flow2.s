; Nested control flow with an early exit, all in one dispatch:
;   dword 0: sum over i in 1..4 of sum over j in 1..i of j = 1+3+6+10 = 20
;   dword 1: the number of (i, j) pairs with j < i for i in 1..4 = 0+1+2+3 = 6
;   dword 2: the first i whose square exceeds 10, counted from 1 = 4
; The inner loop is nested inside the outer one and the third loop leaves through
; a conditional branch, so the structuring pass sees a nested loop and a loop
; with an exit test in the middle rather than only at the top.
.text
.globl flow2
flow2:
  ; outer: i = 1..4 in s0, sum in v1, pair count in v2
  s_mov_b32 s0, 1
  s_mov_b32 s1, 5
  v_mov_b32 v1, 0
  v_mov_b32 v2, 0
OUTER:
  s_cmp_lt_u32 s0, s1
  s_cbranch_scc0 OUTER_DONE
  ; inner: j = 1..i-1 in s2
  s_mov_b32 s2, 1
INNER:
  s_cmp_lt_u32 s2, s0
  s_cbranch_scc0 INNER_DONE
  v_add_nc_u32 v1, v1, s2
  v_add_nc_u32 v2, v2, 1
  s_add_u32 s2, s2, 1
  s_branch INNER
INNER_DONE:
  ; the last term of each row is i itself
  v_add_nc_u32 v1, v1, s0
  s_add_u32 s0, s0, 1
  s_branch OUTER
OUTER_DONE:
  ; early exit: i = 1; while (i * i <= 10) i++
  s_mov_b32 s3, 1
SQUARE:
  s_mul_i32 s4, s3, s3
  s_cmp_le_u32 s4, 10
  s_cbranch_scc0 SQUARE_DONE
  s_add_u32 s3, s3, 1
  s_branch SQUARE
SQUARE_DONE:
  v_mov_b32 v3, s3
  v_mov_b32 v10, 0
  global_store_dword v10, v1, s[0:1]
  v_mov_b32 v11, 4
  global_store_dword v11, v2, s[0:1]
  v_mov_b32 v12, 8
  global_store_dword v12, v3, s[0:1]
  s_endpgm
