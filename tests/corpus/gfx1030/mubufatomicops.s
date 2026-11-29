; Buffer atomics on one dword, whose initial word the harness seeds (--init).
; The descriptor occupies s0..s3, so the offset register is s4 (pushed as zero):
; writing `0` there would name s0, which holds the descriptor base itself.
; The operand lives in VDATA (which receives the old value): add 5, swap in
; 0x1234, then a matching compare-exchange, whose comparator is VDATA and whose
; new value is the next register. The word is not stored first: a relaxed
; physical-pointer atomic is not ordered against a preceding plain store, and
; the store/atomic pair reads stale memory on this driver.
.text
.globl mubufatomicops
mubufatomicops:
  v_mov_b32 v0, 0
  ; add 5: old 10, memory 15
  v_mov_b32 v3, 5
  buffer_atomic_add v3, v0, s[0:3], s4 offen
  ; swap 0x1234 in: old 15, memory 0x1234
  v_mov_b32 v5, 0x1234
  buffer_atomic_swap v5, v0, s[0:3], s4 offen
  ; cmpswap: comparator 0x1234, new value 0x7777
  v_mov_b32 v6, 0x1234
  v_mov_b32 v7, 0x7777
  buffer_atomic_cmpswap v[6:7], v0, s[0:3], s4 offen
  v_mov_b32 v8, 0
  buffer_load_dword v9, v8, s[0:3], s4 offen
  v_mov_b32 v10, 0
  global_store_dword v10, v3, s[0:1]
  v_mov_b32 v10, 4
  global_store_dword v10, v5, s[0:1]
  v_mov_b32 v10, 8
  global_store_dword v10, v6, s[0:1]
  v_mov_b32 v10, 12
  global_store_dword v10, v9, s[0:1]
  s_endpgm
