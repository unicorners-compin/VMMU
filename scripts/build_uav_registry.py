#!/usr/bin/env python3
from __future__ import annotations

import csv
import json
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 4:
        print("Usage: build_uav_registry.py <map_csv> <out_json> <out_csv>")
        return 1

    map_csv = Path(sys.argv[1])
    out_json = Path(sys.argv[2])
    out_csv = Path(sys.argv[3])

    rows = []
    with map_csv.open("r", encoding="utf-8") as f:
        reader = csv.reader(f)
        for r in reader:
            if not r or r[0].startswith("#"):
                continue
            if len(r) < 15:
                continue
            uav_id = int(r[0])
            rows.append(
                {
                    "uav_id": uav_id,
                    "peer_ip_hex": r[1],
                    "session_id": int(r[2]),
                    "state": {
                        "vaddr": int(r[3]),
                        "size": int(r[4]),
                        "region_id": int(r[5]),
                        "generation": int(r[6]),
                        "total_chunks": int(r[7]),
                        "ack_window": int(r[8]),
                    },
                    "cmd": {
                        "vaddr": int(r[9]),
                        "size": int(r[10]),
                        "region_id": int(r[11]),
                        "generation": int(r[12]),
                        "total_chunks": int(r[13]),
                        "ack_window": int(r[14]),
                    },
                    "group_id": uav_id % 10,
                }
            )

    rows.sort(key=lambda x: x["uav_id"])

    out_json.parent.mkdir(parents=True, exist_ok=True)
    out_csv.parent.mkdir(parents=True, exist_ok=True)

    with out_json.open("w", encoding="utf-8") as f:
        json.dump({"uav_count": len(rows), "uavs": rows}, f, ensure_ascii=False, indent=2)

    with out_csv.open("w", encoding="utf-8", newline="") as f:
        writer = csv.writer(f)
        writer.writerow([
            "uav_id",
            "group_id",
            "session_id",
            "state_region_id",
            "cmd_region_id",
            "state_vaddr",
            "cmd_vaddr",
        ])
        for r in rows:
            writer.writerow([
                r["uav_id"],
                r["group_id"],
                r["session_id"],
                r["state"]["region_id"],
                r["cmd"]["region_id"],
                r["state"]["vaddr"],
                r["cmd"]["vaddr"],
            ])

    print(f"OK uav_count={len(rows)} json={out_json} csv={out_csv}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
