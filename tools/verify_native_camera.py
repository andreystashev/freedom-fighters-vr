#!/usr/bin/env python3
"""Read-only native-camera fixture check against the user's own executable."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from inspect_game import PEImage

SHA256 = "eaeab2ed4431fdc528864c81e2a410f47e1ff3a783d671da84d3af721e7e506f"


def verify(path):
    data = Path(path).read_bytes()
    pe = PEImage(data)
    checks = {"i386": pe.machine == 0x14C and pe.bits == 32,
              "sha256": hashlib.sha256(data).hexdigest() == SHA256}

    def raw(rva, size):
        offset = pe.rva_to_offset(rva, size)
        return data[offset:offset + size]

    def ptr(rva):
        return struct.unpack("<I", raw(rva, 4))[0] - pe.image_base

    checks["pose_seam"] = raw(0xFD7A4, 16) == bytes.fromhex(
        "8b4f44 8d55e0 52 8d55bc 52 8b01 ff507c")
    checks["native_pose_getter"] = raw(0x5ECB0, 12) == bytes.fromhex(
        "558bec 8b4908 5d e924c60700")
    checks["find_route"] = raw(0x5E0F0, 9) == bytes.fromhex("558bec 83ec0c 57 8bf9")
    checks["base_pose_setter_slot"] = ptr(0x27D738 + 0x7C) == 0x5F9A0
    checks["ff_pose_setter_slot"] = ptr(0x2B1640 + 0x7C) == 0x5F9A0
    checks["base_pose_getter_slot"] = ptr(0x27D738 + 0x80) == 0x5ECB0
    checks["ff_pose_getter_slot"] = ptr(0x2B1640 + 0x80) == 0x5ECB0
    checks["frustum_slot"] = ptr(0x27D738 + 0x26C) == 0x463E0
    checks["ff_follow_update_slot"] = ptr(0x2B4BD8 + 0xC8) == 0x1C9EF0
    checks["concrete_ff_route_name"] = raw(0x2ACFFC, 10) == b"FFCamera1\0"
    checks["native_frustum_signature"] = raw(0x463E0, 9) == bytes.fromhex("558bec 81ec84000000")
    checks["cached_projection_signature"] = raw(0x210750, 9) == bytes.fromhex("558bec 51 8b4508 85c0")
    checks["native_aim_updater_signature"] = raw(0x1D23C0, 8) == bytes.fromhex("558bec 51 f30f101d")
    checks["helper_class_vtable"] = ptr(0x2B4DC4 + 0x8) == 0x1CFBE0
    checks["helper_owner_cached_after_lookup"] = raw(0x1CB356, 14) == bytes.fromhex("8b875a080000 8bce 898671040000")
    checks["owned_projection_builder_signature"] = raw(0x209750, 12) == bytes.fromhex("558bec83ec108b55100f57db")
    checks["render_near_clamp"] = raw(0x209810, 5) == bytes.fromhex("f30f5f4664") and struct.unpack("<f", raw(0x279534, 4))[0] == 5.0
    checks["hero_root_pose_slot"] = ptr(0x2AC050 + 0x80) == 0x5ECB0
    checks["bone_finisher_signature"] = raw(0x247930, 9) == bytes.fromhex("558bec8b8191020000")
    checks["bone_finisher_abi_callsite"] = raw(0x259FA7, 19) == bytes.fromhex("56ff716c8bcbe8feecffff508bcfe876d9feff")
    checks["skin_palette_getter_signature"] = raw(0x258D00, 7) == bytes.fromhex("8a413f84c0750e")
    checks["skin_palette_submission_call"] = raw(0x2180B4, 5) == bytes.fromhex("e8470c0400")
    checks["skin_draw_submission_call"] = raw(0x218391, 6) == bytes.fromhex("ff961c010000")
    checks["weapon_target_setter"] = raw(0x71360,14) == bytes.fromhex("558bec8b55088b028981aa000000") and ptr(0x28729C+0x32C)==0x71360
    checks["weapon_target_getter"] = ptr(0x28729C+0x330)==0x6EBF0
    checks["geometry_world_pose"] = raw(0xDB2E0,11)==bytes.fromhex("558bec5356578b7d088bf1")
    checks["attachment_bone_getter"] = raw(0x247150,8)==bytes.fromhex("558becb834120000") and ptr(0x2C2884+0x10)==0x247150
    checks["weapon_hand_marker"] = raw(0x288850,12)==b"PosBox_Hand\0" and raw(0x6E5B0,10)==bytes.fromhex("8b516885d2750333c0c3")
    muzzle_init = bytes.fromhex("568bf16a0068b48a68008b06ff905c02000085c08bd66a000f45d08bce8b0668c88a680089961b010000")
    crosshair_registration = bytes.fromhex("68f84271006884fe6a0068a0fe6a00")
    crosshair_use = bytes.fromhex("3815f84271000f45c2898154030000")
    checks["weapon_muzzle_marker"] = raw(0x288AB4,18)==b"PosBox_MuzzleExit\0" and raw(0x6C520,len(muzzle_init))==muzzle_init
    checks["native_crosshair_switch"] = raw(0x1A4EBD,len(crosshair_registration))==crosshair_registration and raw(0x1A6F58,len(crosshair_use))==crosshair_use
    return {"path": str(path), "sha256": hashlib.sha256(data).hexdigest(),
            "supported": all(checks.values()), "checks": checks}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable")
    result = verify(parser.parse_args().executable)
    print(json.dumps(result, indent=2))
    raise SystemExit(0 if result["supported"] else 1)
