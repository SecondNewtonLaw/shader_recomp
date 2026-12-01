; EXEC as a 64-bit mask: the model reports the invocation's own lane bit, so a
; saved mask round-trips and equals 1 << lane.
;   s[0:1] = exec;  exec = s[0:1];  s[2:3] = exec
;   lane = mbcnt(-1, 0);  want = 1 << lane
;   store (saved == restored) && (saved == want)
; Every lane stores the same answer, so the buffer word is deterministic.
.text
.globl execmask
execmask:
  s_mov_b64 s[0:1], exec
  s_mov_b64 exec, s[0:1]
  s_mov_b64 s[2:3], exec
  v_mbcnt_lo_u32_b32 v0, -1, 0
  v_mov_b32 v1, 1
  v_lshlrev_b32 v2, v0, v1
  v_mov_b32 v3, s0
  v_mov_b32 v4, s2
  v_cmp_eq_u32 vcc_lo, v3, v4
  v_mov_b32 v5, 1
  v_mov_b32 v6, 0
  v_cndmask_b32 v7, v5, v6
  v_cmp_eq_u32 vcc_lo, v3, v2
  v_cndmask_b32 v8, v7, v6
  v_mov_b32 v20, 0
  global_store_dword v20, v8, s[0:1]
  s_endpgm
