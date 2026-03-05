#!/usr/bin/env python3
from __future__ import annotations

import json
import sys
from pathlib import Path


def fail(msg: str) -> int:
    print(f"FAIL: {msg}")
    return 2


def main() -> int:
    if len(sys.argv) != 3:
        print("Usage: validate_uav_registry.py <registry_json> <expected_uav_count>")
        return 1

    path = Path(sys.argv[1])
    expected = int(sys.argv[2])

    data = json.loads(path.read_text(encoding="utf-8"))
    uavs = data.get("uavs", [])

    if len(uavs) != expected:
        return fail(f"uav_count mismatch got={len(uavs)} expected={expected}")

    seen_uav = set()
    seen_state_region = set()
    seen_cmd_region = set()
    seen_state_vaddr = set()
    seen_cmd_vaddr = set()

    for u in uavs:
        uav_id = int(u["uav_id"])
        if uav_id in seen_uav:
            return fail(f"duplicate uav_id={uav_id}")
        seen_uav.add(uav_id)

        sr = int(u["state"]["region_id"])
        cr = int(u["cmd"]["region_id"])
        sv = int(u["state"]["vaddr"])
        cv = int(u["cmd"]["vaddr"])

        if sr in seen_state_region:
            return fail(f"duplicate state_region_id={sr}")
        if cr in seen_cmd_region:
            return fail(f"duplicate cmd_region_id={cr}")
        if sv in seen_state_vaddr:
            return fail(f"duplicate state_vaddr={sv}")
        if cv in seen_cmd_vaddr:
            return fail(f"duplicate cmd_vaddr={cv}")

        seen_state_region.add(sr)
        seen_cmd_region.add(cr)
        seen_state_vaddr.add(sv)
        seen_cmd_vaddr.add(cv)

    print(
        "OK "
        f"uav_count={len(uavs)} "
        f"state_region_unique={len(seen_state_region)} "
        f"cmd_region_unique={len(seen_cmd_region)}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
