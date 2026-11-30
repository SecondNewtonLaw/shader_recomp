; The GWS semaphore forms, modelled as workgroup-memory counters: resource 0 is
; dword 960 (byte 3840), so an LDS read addressed by that byte offset shows it.
; init 0, +1, +1, -1 -> 1; bulk release 5 -> 6; release all -> 0; ordered count
; returns the old value and adds one -> 0 then 1.
.text
.globl gwsops
gwsops:
  v_mov_b32 v1, 0
  ds_gws_init v1 gds
  ds_gws_sema_v gds
  ds_gws_sema_v gds
  ds_gws_sema_p gds
  v_mov_b32 v1, 5
  ds_gws_sema_br v1 gds
  v_mov_b32 v3, 3840
  ds_read_b32 v4, v3
  v_mov_b32 v5, 0
  global_store_dword v5, v4, s[0:1]
  ds_gws_sema_release_all gds
  ds_read_b32 v4, v3
  v_mov_b32 v5, 4
  global_store_dword v5, v4, s[0:1]
  v_mov_b32 v2, 0
  ds_ordered_count v2, v3 gds
  ds_read_b32 v4, v3
  v_mov_b32 v5, 8
  global_store_dword v5, v4, s[0:1]
  v_mov_b32 v5, 12
  global_store_dword v5, v2, s[0:1]
  s_endpgm

