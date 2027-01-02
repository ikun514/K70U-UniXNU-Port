; SPDX-License-Identifier: BSD-2-Clause-Patent
; N12 full frame. Dispatch 153 by 678 groups of 8 by 4 threads.
; Each uint2 holds two adjacent pairs of half-float bit patterns.
; The immutable lookup packs sRGB into byte 0 and linear alpha into byte 3.
target triple = "air64-apple-ios27.2.0"

define void @rothko_rgha(<2 x i32> addrspace(1)* %source, i32 addrspace(1)* %dest, i32 addrspace(1)* %lut, <2 x i32> addrspace(1)* %pitches, <2 x i32> %gid) {
entry:
  %x = extractelement <2 x i32> %gid, i32 0
  %y = extractelement <2 x i32> %gid, i32 1
  %xok = icmp ult i32 %x, 1220
  %yok = icmp ult i32 %y, 2712
  %inbounds = and i1 %xok, %yok
  br i1 %inbounds, label %draw, label %done
draw:
  %pitch = load <2 x i32>, <2 x i32> addrspace(1)* %pitches, align 8
  %sp = extractelement <2 x i32> %pitch, i32 0
  %dp = extractelement <2 x i32> %pitch, i32 1
  %sy = mul i32 %sp, %y
  %dy = mul i32 %dp, %y
  %si = add i32 %sy, %x
  %di = add i32 %dy, %x
  %src = getelementptr <2 x i32>, <2 x i32> addrspace(1)* %source, i32 %si
  %dst = getelementptr i32, i32 addrspace(1)* %dest, i32 %di
  %raw = load <2 x i32>, <2 x i32> addrspace(1)* %src, align 8
  %rg = extractelement <2 x i32> %raw, i32 0
  %ba = extractelement <2 x i32> %raw, i32 1
  %ri = and i32 %rg, 65535
  %gi = lshr i32 %rg, 16
  %bi = and i32 %ba, 65535
  %ai = lshr i32 %ba, 16
  %rp = getelementptr i32, i32 addrspace(1)* %lut, i32 %ri
  %gp = getelementptr i32, i32 addrspace(1)* %lut, i32 %gi
  %bp = getelementptr i32, i32 addrspace(1)* %lut, i32 %bi
  %ap = getelementptr i32, i32 addrspace(1)* %lut, i32 %ai
  %r = load i32, i32 addrspace(1)* %rp, align 4
  %g = load i32, i32 addrspace(1)* %gp, align 4
  %b = load i32, i32 addrspace(1)* %bp, align 4
  %a = load i32, i32 addrspace(1)* %ap, align 4
  %red = shl i32 %r, 16
  %green = shl i32 %g, 8
  %blue = and i32 %b, 255
  %alpha = and i32 %a, -16777216
  %bg = or i32 %blue, %green
  %ra = or i32 %red, %alpha
  %packed = or i32 %bg, %ra
  store i32 %packed, i32 addrspace(1)* %dst, align 4
  br label %done
done:
  ret void
}

!air.kernel = !{!0}
!0 = !{void (<2 x i32> addrspace(1)*, i32 addrspace(1)*, i32 addrspace(1)*, <2 x i32> addrspace(1)*, <2 x i32>)* @rothko_rgha, !1, !2, !8}
!1 = !{}
!2 = !{!3, !4, !5, !6, !7}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"source"}
!4 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"dest"}
!5 = !{i32 2, !"air.buffer", !"air.location_index", i32 2, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"lut"}
!6 = !{i32 3, !"air.buffer", !"air.location_index", i32 3, i32 1, !"air.read", !"air.address_space", i32 1, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"pitches"}
!7 = !{i32 4, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
!8 = !{!"air.reqd_workgroup_size", i32 8, i32 4, i32 1}
