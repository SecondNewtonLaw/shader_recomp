; image_get_lod asks the sampler for the level its derivatives imply and the
; unclamped level. A compute invocation has no derivatives of its own, so the
; emitter declares the derivative group Vulkan needs for the query (a set of
; quads, which also forces both of the first two local sizes to be even). With a
; degenerate derivative the device reports level zero and an extreme unclamped
; level; the interpreter models both as zero.
.text
.globl imagegetlod
imagegetlod:
  v_mov_b32 v4, 0.125
  v_mov_b32 v5, 0.125
  image_get_lod v[0:1], v[4:5], s[0:7], s[8:11] dmask:0x3 dim:2d
  v_mov_b32 v8, 0
  global_store_dword v8, v0, s[0:1]
  v_mov_b32 v9, 4
  global_store_dword v9, v1, s[0:1]
  s_endpgm
