; SPDX-License-Identifier: BSD-2-Clause-Patent
; Hand-written typed-pointer AIR input for NativeMetal's LLVM bitcode reader.
; Launch 16x24 threads. Blend BGRA8 pairs in place, row pitch 144.
target triple = "air64-apple-ios27.2.0"

define void @rothko_blend(<2 x i32> addrspace(1)* %rows, <2 x i32> %gid) {
entry:
  %x = extractelement <2 x i32> %gid, i32 0
  %y = extractelement <2 x i32> %gid, i32 1
  %xok = icmp ult i32 %x, 16
  %yok = icmp ult i32 %y, 24
  %inbounds = and i1 %xok, %yok
  br i1 %inbounds, label %draw, label %done
draw:
  %dy = mul i32 %y, 8
  %b = sub i32 240, %dy
  %g = mul i32 %y, 2560
  %r = shl i32 %x, 20
  %bg = or i32 %b, %g
  %ra = or i32 %r, -16777216
  %even = or i32 %bg, %ra
  %odd = add i32 %even, 524288
  %lo = insertelement <2 x i32> undef, i32 %even, i32 0
  %pair = insertelement <2 x i32> %lo, i32 %odd, i32 1
  %pitch = mul i32 %y, 18
  %column = add i32 %x, 1
  %idx = add i32 %pitch, %column
  %dst = getelementptr <2 x i32>, <2 x i32> addrspace(1)* %rows, i32 %idx
  ; Average opaque channels independently, rounding down without cross-byte carries.
  %bgra = load <2 x i32>, <2 x i32> addrspace(1)* %dst, align 8
  %both = and <2 x i32> %pair, %bgra
  %delta = xor <2 x i32> %pair, %bgra
  %masked = and <2 x i32> %delta, <i32 -16843010, i32 -16843010>
  %half = lshr <2 x i32> %masked, <i32 1, i32 1>
  %mixed = add <2 x i32> %both, %half
  store <2 x i32> %mixed, <2 x i32> addrspace(1)* %dst, align 8
  br label %done
done:
  ret void
}

!air.kernel = !{!0}
!0 = !{void (<2 x i32> addrspace(1)*, <2 x i32>)* @rothko_blend, !1, !2, !5}
!1 = !{}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"rows"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
!5 = !{!"air.reqd_workgroup_size", i32 8, i32 4, i32 1}
