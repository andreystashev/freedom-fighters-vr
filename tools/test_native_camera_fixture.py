#!/usr/bin/env python3
"""Execute the user's original GOG camera/aim routines in an x86 emulator.

This reads Freedom.Exe; it never starts the game, opens its process or writes
the executable. Requires Unicorn 2.x (`pip install unicorn`), optionally in
--unicorn-dir. Win32 and game systems are absent; only identified CRT tan,
cos, sin and memset leaves are replaced with equivalent test implementations.
"""
import argparse
import itertools
import json
import math
from pathlib import Path
import struct
import sys
from inspect_game import PEImage
from verify_native_camera import verify


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable")
    parser.add_argument("--unicorn-dir")
    args = parser.parse_args()
    if args.unicorn_dir:
        sys.path.insert(0, str(Path(args.unicorn_dir).resolve()))
    from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_ESP, UC_X86_REG_EIP, UC_X86_REG_ECX, UC_X86_REG_EAX
    from unicorn.x86_const import UC_X86_REG_ESI, UC_X86_REG_EBP, UC_X86_REG_XMM0
    from unicorn.x86_const import UC_X86_REG_EBX, UC_X86_REG_EDI
    profile = verify(args.executable)
    assert profile["supported"], "Unknown game fixture; no emulation performed"
    pe = PEImage(Path(args.executable).read_bytes())
    sentinel, stack, heap = 0x71000000, 0x701FF000, 0x20000000

    class Fixture:
        def __init__(self):
            self.u = Uc(UC_ARCH_X86, UC_MODE_32)
            self.u.mem_map(pe.image_base, (pe.size_of_image + 4095) & -4096)
            self.u.mem_write(pe.image_base, pe.data[:pe.size_of_headers])
            for section in pe.sections:
                if section["raw_size"]:
                    self.u.mem_write(pe.image_base + section["rva"], pe.data[
                        section["raw_offset"]:section["raw_offset"] + section["raw_size"]])
            self.u.mem_map(heap, 0x200000)
            self.u.mem_map(0x70000000, 0x200000)
            self.u.mem_map(sentinel, 0x1000)
            self.u.hook_add(UC_HOOK_CODE, self.hook)
            self.stop = sentinel
            self.done = False
            self.integer(0x70039C, heap + 0x1000)
            self.floating(heap + 0x1048, 1 / 60)

        def integer(self, address, value):
            self.u.mem_write(address, struct.pack("<I", value))

        def floating(self, address, value):
            self.u.mem_write(address, struct.pack("<f", value))

        def floats(self, address, count):
            return struct.unpack("<" + "f" * count, self.u.mem_read(address, count * 4))

        def ret(self):
            sp = self.u.reg_read(UC_X86_REG_ESP)
            address = struct.unpack("<I", self.u.mem_read(sp, 4))[0]
            self.u.reg_write(UC_X86_REG_ESP, sp + 4)
            self.u.reg_write(UC_X86_REG_EIP, address)

        def hook(self, uc, address, size, data):
            if address == self.stop:
                self.done = True
                uc.emu_stop()
            elif address == 0x634DA0:  # Identified CRT memset.
                sp = uc.reg_read(UC_X86_REG_ESP)
                dest, value, count = struct.unpack("<III", uc.mem_read(sp + 4, 12))
                assert count < 65536
                uc.mem_write(dest, bytes([value & 255]) * count)
                uc.reg_write(UC_X86_REG_EAX, dest)
                self.ret()
            elif address in (0x634E3C, 0x634E00, 0x634E06):
                value = struct.unpack("<d", uc.reg_read(UC_X86_REG_XMM0).to_bytes(16, "little")[:8])[0]
                fn = {0x634E3C: math.tan, 0x634E00: math.cos, 0x634E06: math.sin}[address]
                result = int.from_bytes(struct.pack("<d", fn(value)) + bytes(8), "little")
                uc.reg_write(UC_X86_REG_XMM0, result)
                self.ret()

        def run(self, address, this, arguments=b"", stop=sentinel):
            self.stop, self.done = stop, False
            self.u.reg_write(UC_X86_REG_ESP, stack)
            self.u.reg_write(UC_X86_REG_ECX, this)
            self.u.mem_write(stack, struct.pack("<I", sentinel) + arguments)
            self.u.emu_start(address, 0, count=200000)
            assert self.done, "Native routine exceeded its instruction budget"

    results = {"frustum_cases": 0, "aim_update_cases": 0, "native_basis_cases": 0, "world_projection_cases": 0, "skin_palette_cases": 0}
    for width, height, near in ((640, 480, 1), (1280, 720, .1), (800, 1200, 9)):
        fixture = Fixture()
        renderer, renderer_table = heap + 0x5000, heap + 0x6000
        camera, camera_table = heap + 0x7000, heap + 0x8000
        output, rect = heap + 0x9000, heap + 0x9100
        stub = heap + 0x180000
        fixture.u.mem_write(stub, b"\xb8" + struct.pack("<I", width) + b"\xc3")
        fixture.u.mem_write(stub + 16, b"\xb8" + struct.pack("<I", height) + b"\xc3")
        fixture.u.mem_write(stub + 32, b"\xd9\xe8\xc3")  # fld1; ret, aspect getter.
        fixture.integer(renderer, renderer_table)
        fixture.integer(renderer_table + 0xD8, stub)
        fixture.integer(renderer_table + 0xDC, stub + 16)
        fixture.integer(renderer_table + 0xE8, stub + 32)
        fixture.integer(camera, camera_table)
        fixture.integer(camera_table + 0x248, stub + 32)
        fixture.floating(camera + 0x5C, 1.17633)
        fixture.floating(camera + 0x64, near)
        fixture.floating(camera + 0x68, 30000)
        fixture.u.mem_write(rect, struct.pack("<4i", 0, 0, width, height))
        fixture.run(0x609750, renderer, struct.pack("<4I", output, camera, rect, 0))
        assert fixture.u.reg_read(UC_X86_REG_EAX) == output
        assert fixture.u.reg_read(UC_X86_REG_ESP) == stack + 20  # thiscall ret 0x10.
        matrix = fixture.floats(output, 16)
        focal = 1 / math.tan(1.17633 / 2)
        assert abs(matrix[0] - focal) < 1e-5
        assert abs(matrix[5] - focal * width / height) < 1e-5
        assert abs(-matrix[14] / matrix[10] - max(5, near)) < 1e-5
        assert matrix[11] == 1 and matrix[15] == 0
        results["world_projection_cases"] += 1
    horizontal, vertical = 1.25 * 1.05, 1.4 * 1.05
    for width, height, viewport in ((1280, 720, 1), (1919, 1081, .73), (800, 1200, 1.4)):
        fixture = Fixture()
        fixture.floating(heap + 0x181, viewport)
        fov = 2 * math.atan(horizontal)
        scale = vertical / horizontal * width / height / viewport
        fixture.run(0x4463E0, heap, struct.pack("<fffIIf", fov, 5, 60000, width, height, scale))
        perspective, aspect = fixture.floats(heap + 0x58, 1)[0], fixture.floats(heap + 0x40, 1)[0]
        assert abs(perspective - .5 / horizontal) < 1e-5
        assert abs(aspect - viewport * horizontal / vertical) < 1e-5
        planes = [fixture.floats(heap + 0xB0 + index * 16, 4) for index in range(6)]
        # The actual native clip-plane writes must contain all requested eye
        # boundary rays, including non-square viewports and viewport scaling.
        for x, y in itertools.product((-1.25 * 100, .8 * 100), (-.65 * 100, 1.4 * 100)):
            assert all(a * x + b * y + c * 100 + d >= -.001 for a, b, c, d in planes)
        results["frustum_cases"] += 1

    for yaw, pitch in ((-2.4, .45), (-3.13, -.7), (3.13, .8), (0, 0)):
        fixture = Fixture()
        helper = heap + 0x2000
        for offset, value in ((0xA54, yaw), (0xAE9, yaw), (0xA5C, pitch), (0xAED, pitch),
                              (0xA96, -1.22173047), (0xA9A, 1.04719758)):
            fixture.floating(helper + offset, value)
        fixture.run(0x5D23C0, helper)
        actual_yaw, actual_pitch = fixture.floats(helper + 0xAE9, 2)
        assert abs(actual_yaw - yaw) < 1e-5 and abs(actual_pitch - pitch) < 1e-5
        results["aim_update_cases"] += 1
        # Execute the original basis constructor block used by native aiming.
        fixture.u.reg_write(UC_X86_REG_ESI, helper)
        fixture.u.reg_write(UC_X86_REG_EBP, stack - 1024)
        fixture.run(0x5CF8EB, helper, stop=0x5CF976)
        front = fixture.floats(helper + 0xC89, 3)
        expected = (math.cos(yaw) * math.cos(pitch), math.sin(pitch), math.sin(yaw) * math.cos(pitch))
        assert all(abs(a - b) < 1e-5 for a, b in zip(front, expected))
        basis = fixture.floats(helper + 0xC89, 9)
        right = (math.sin(yaw), 0, -math.cos(yaw))
        up = tuple(expected[(i+1)%3]*right[(i+2)%3]-expected[(i+2)%3]*right[(i+1)%3] for i in range(3))
        assert all(abs(a-b)<1e-5 for a,b in zip(basis, expected+up+right))
        results["native_basis_cases"] += 1
    def pose(yaw, pitch, position, scale=1):
        f = (math.sin(yaw)*math.cos(pitch), math.sin(pitch), math.cos(yaw)*math.cos(pitch))
        r = (math.cos(yaw), 0, -math.sin(yaw))
        u = tuple(f[(i+1)%3]*r[(i+2)%3]-f[(i+2)%3]*r[(i+1)%3] for i in range(3))
        return tuple(x*scale for x in f+u+r)+position
    def point(p, v):
        return tuple(p[6+i]*v[0]+p[3+i]*v[1]+p[i]*v[2]+p[9+i] for i in range(3))
    for yaw, pitch, scale in itertools.product((0, .4, -2.2), (-.3, .2), (1, .001)):
        fixture = Fixture();current, bind, output = heap+0x2000, heap+0x2100, heap+0x2200
        a, b = pose(yaw,pitch,(-18,139,-37),scale),pose(-.8,.1,(50,110,1))
        fixture.u.mem_write(current,struct.pack('<12f',*a));fixture.u.mem_write(bind,struct.pack('<12f',*b))
        fixture.u.reg_write(UC_X86_REG_EBP,stack-1024);fixture.u.reg_write(UC_X86_REG_EBX,current+0x28)
        fixture.u.reg_write(UC_X86_REG_EDI,bind);fixture.u.reg_write(UC_X86_REG_ESI,output+0x18)
        # Original loop body including all native transpose, multiply and point leaves.
        fixture.run(0x65BE40,0,stop=0x65BEFC);matrix=fixture.floats(output,12)
        for local in ((0,0,0),(1.5,-2,3)):
            source, expected = point(b,local),point(a,local)
            actual = tuple(sum(matrix[row*4+i]*source[i] for i in range(3))+matrix[row*4+3] for row in range(3))
            assert all(abs(x-y)<.0002 for x,y in zip(actual,expected)),(actual,expected)
        results['skin_palette_cases'] += 1
    results['attachment_basis_cases']=0
    reverse=(8,5,2,7,4,1,6,3,0)
    for yaw,pitch in itertools.product((0,.5,-2.2),(-.3,.2)):
        fixture=Fixture();current,inverse,matrix,position=heap+0x4000,heap+0x5000,heap+0x6000,heap+0x6100
        raw=pose(yaw,pitch,(11,150,-27));bind=pose(-.8,.1,(0,0,0))[:9]
        fixture.u.mem_write(current,struct.pack('<12f',*raw));fixture.u.mem_write(inverse,struct.pack('<9f',*bind))
        bp=stack-1024;fixture.u.reg_write(UC_X86_REG_EBP,bp);fixture.u.reg_write(UC_X86_REG_EAX,current);fixture.u.reg_write(UC_X86_REG_ESI,0)
        fixture.integer(bp-0x122C,position);fixture.integer(bp-0x1234,inverse);fixture.integer(bp-0x1230,matrix)
        fixture.run(0x6471E0,0,stop=0x647229)
        work=tuple(raw[i] for i in reverse)
        product=tuple(work[row*3]*bind[6+col]+work[row*3+1]*bind[3+col]+work[row*3+2]*bind[col] for row in range(3) for col in range(3))
        expected=tuple(product[i] for i in reverse)
        assert all(abs(a-b)<1e-5 for a,b in zip(fixture.floats(matrix,9),expected))
        assert fixture.floats(position,3)==raw[9:12]
        results['attachment_basis_cases']+=1
    results['weapon_target_cases']=0
    for target in ((100,200,-300),(-5100,1735,100000),(0,0,0)):
        fixture=Fixture();weapon,source,output=heap+0x4000,heap+0x5000,heap+0x6000
        fixture.u.mem_write(source,struct.pack('<3f',*target))
        fixture.run(0x471360,weapon,struct.pack('<I',source))
        assert fixture.floats(weapon+0xAA,3)==target
        fixture.run(0x46EBF0,weapon,struct.pack('<I',output))
        assert fixture.floats(output,3)==target
        assert fixture.u.reg_read(UC_X86_REG_EAX)==int(any(target))
        results['weapon_target_cases']+=1
    results['geometry_pose_cases']=0
    for with_parent in (False,True):
        fixture=Fixture();geometry,parent,output=heap+0x4000,heap+0x5000,heap+0x6000
        local,root=pose(.5,.2,(10,2,3)),pose(-.8,-.1,(100,50,200))
        fixture.u.mem_write(geometry,struct.pack('<12f',*local));fixture.u.mem_write(parent,struct.pack('<12f',*root))
        fixture.integer(geometry+0x50,parent if with_parent else 0)
        fixture.run(0x4DB2E0,geometry,struct.pack('<II',output,output+36))
        expected=local if not with_parent else tuple(x for start in (0,3,6) for x in tuple(point(root,local[start:start+3])[i]-root[9+i] for i in range(3)))+point(root,local[9:12])
        assert all(abs(a-b)<.0001 for a,b in zip(fixture.floats(output,12),expected))
        results['geometry_pose_cases']+=1
    print(json.dumps({"supported": True, "sha256": profile["sha256"], "passed": results}, indent=2))


if __name__ == "__main__":
    main()
