"""Read-only views of the existing porting record.

The upstream TOML remains authoritative. This module does not change records,
run evidence commands, build images, inspect firmware, or contact a device.
"""
from collections import Counter
from pathlib import Path
import tomllib

STATUSES = ("planned", "implemented", "host-verified", "device-verified")
KINDS = ("source", "host", "device")


def load_record(path):
    with Path(path).open("rb") as file:
        record = tomllib.load(file)
    if record.get("schema_version") != 1:
        raise ValueError("Unsupported porting record schema")
    device = record.get("device")
    if not isinstance(device, dict):
        raise ValueError("Missing device table")
    for key in ("name", "soc", "os_profile", "summary"):
        if not isinstance(device.get(key), str) or not device[key].strip():
            raise ValueError(f"Missing device.{key}")
    areas = record.get("area")
    if not isinstance(areas, list) or not areas:
        raise ValueError("No porting areas")
    seen = set()
    for area in areas:
        if not isinstance(area, dict):
            raise ValueError("Invalid porting area")
        name = area.get("id")
        if not isinstance(name, str) or not name.strip() or name in seen:
            raise ValueError(f"Invalid or duplicate area id: {name}")
        seen.add(name)
        if area.get("status") not in STATUSES:
            raise ValueError(f"Unknown status for {name}: {area.get('status')}")
        for key in ("paths", "limits", "next_action"):
            value = area.get(key)
            if not isinstance(value, list) or not all(isinstance(x, str) for x in value):
                raise ValueError(f"Invalid {name}.{key}")
        evidence_items = area.get("evidence", [])
        if not isinstance(evidence_items, list):
            raise ValueError(f"Invalid evidence list in {name}")
        for evidence in evidence_items:
            if not isinstance(evidence, dict) or evidence.get("kind") not in KINDS:
                raise ValueError(f"Unknown evidence kind in {name}")
    return record


def summarize(record, area_ids=()):
    """Select areas without guessing which experiment is latest."""
    areas = record["area"]
    known = {area["id"] for area in areas}
    missing = set(area_ids) - known
    if missing:
        raise ValueError("Unknown area(s): " + ", ".join(sorted(missing)))
    rows = []
    for area in areas:
        if area_ids and area["id"] not in area_ids:
            continue
        n = Counter(item["kind"] for item in area.get("evidence", []))
        rows.append({
            "id": area["id"],
            "status": area["status"],
            "evidence_count": {kind: n[kind] for kind in KINDS},
            "limits": area["limits"],
            "next_action": area["next_action"],
            "paths": area["paths"],
        })
    return {"device": record["device"], "areas": rows}
