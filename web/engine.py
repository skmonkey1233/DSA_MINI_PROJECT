"""
Irrigation decision engine (Python mirror of the C++ phases 3-9).

Every rule and constant here matches the C++ sources exactly, so the web
dashboard and `phase9_dashboard --json` always produce the same schedule:

    Phase 3  moisture status            -> moisture_status()
    Phase 4  weather advisory           -> advisory()
    Phase 5  water requirement          -> water_requirement()
    Phase 6  priority score + max-heap  -> priority() + MaxHeap
    Phase 7  FIFO dispatch + sources    -> allocate()
    Phase 8  irrigation method          -> method_plan()
    Phase 9  integrated dashboard       -> run_pipeline()

The engine also records a *trace* of the data structures it uses (hash-map
lookups, every heap push/pop with the heap array, the dispatch queue and each
source decision) so the UI can show the DSA working step by step.
"""

from collections import deque

# ── Constants (identical to the C++ constexpr values) ────────────────────────
LITRES_PER_HA_PER_MOISTURE_PCT = 10000.0
LITRES_PER_HA_PER_RAIN_MM = 10000.0
EFFECTIVE_RAIN_FACTOR = 0.75
CRITICAL_BOOST = 100.0
TEMP_BASELINE_C = 30.0
TEMP_SCORE_PER_DEGREE = 2.0
RAIN_PENALTY_PER_MM = 1.5
MAX_RAIN_PENALTY = 30.0
SUFFICIENT_RAIN_MM = 10.0       # phase 4
RAIN_SOON_HOURS = 24            # phase 4
HEAT_ALERT_C = 38.0             # phase 4
LOW_RAIN_MM = 5.0               # phase 4


# ── Phase 3: moisture status ────────────────────────────────────────────────
def moisture_status(moisture, crop):
    if moisture >= crop["ideal"]:
        return "Safe"
    if moisture < crop["min"]:
        return "Critical"
    return "Needs Water"


# ── Phase 4: weather advisory ───────────────────────────────────────────────
def advisory(status, forecast):
    rain_soon = forecast["window"] <= RAIN_SOON_HOURS and forecast["rain"] >= SUFFICIENT_RAIN_MM
    hot_dry = forecast["temp"] >= HEAT_ALERT_C and forecast["rain"] < LOW_RAIN_MM
    if status == "Critical":
        return "Irrigate immediately", "Moisture is below the crop minimum; forecast rain is not used to delay critical irrigation."
    if status == "Safe":
        return "Monitor only", "Moisture is already at or above the crop's ideal level."
    if rain_soon:
        return "Postpone for rain", "At least 10 mm of rain is expected within 24 hours; recheck moisture afterwards."
    if hot_dry:
        return "Irrigate soon (heat alert)", "High temperature with little rain forecast will increase moisture loss."
    return "Schedule irrigation", "Moisture is below ideal and no sufficient near-term rain is forecast."


# ── Phase 5: water requirement ──────────────────────────────────────────────
def water_requirement(field, crop, soil, moisture, forecast, status):
    deficit = max(0.0, crop["ideal"] - moisture)
    gross = deficit * field["area"] * LITRES_PER_HA_PER_MOISTURE_PCT * soil["multiplier"]
    rain_volume = forecast["rain"] * field["area"] * LITRES_PER_HA_PER_RAIN_MM * EFFECTIVE_RAIN_FACTOR
    credit = 0.0 if status == "Critical" else min(gross, rain_volume)
    water = 0.0 if status == "Safe" else max(0.0, gross - credit)
    return {"deficit": deficit, "gross": gross, "rain_volume": rain_volume, "credit": credit, "water": water}


# ── Phase 6: priority score ─────────────────────────────────────────────────
def priority(crop, forecast, status, deficit):
    parts = []
    base = deficit * crop["weight"] * 10.0
    parts.append({"label": f"Deficit {deficit:g}% x weight {crop['weight']:g} x 10", "value": base})
    score = base
    if status == "Critical":
        score += CRITICAL_BOOST
        parts.append({"label": "Critical moisture boost", "value": CRITICAL_BOOST})
    heat = max(0.0, forecast["temp"] - TEMP_BASELINE_C) * TEMP_SCORE_PER_DEGREE
    if heat > 0:
        parts.append({"label": f"Heat stress ({forecast['temp']:g} C above 30 C x 2)", "value": heat})
    score += heat
    if status != "Critical" and forecast["window"] <= 24:
        penalty = min(MAX_RAIN_PENALTY, forecast["rain"] * RAIN_PENALTY_PER_MM)
        if penalty > 0:
            parts.append({"label": f"Near-term rain ({forecast['rain']:g} mm x 1.5, max 30)", "value": -penalty})
        score -= penalty
    return max(0.0, score), parts


class MaxHeap:
    """Binary max-heap keyed on (score desc, field id asc).

    Same ordering as the C++ comparator
        a.score == b.score ? a.id > b.id : a.score < b.score
    used by std::priority_queue in phases 6, 7 and 9.
    """

    def __init__(self):
        self.a = []
        self.comparisons = 0

    @staticmethod
    def _before(x, y):  # True if x should be popped before y
        if x["score"] == y["score"]:
            return x["field_id"] < y["field_id"]
        return x["score"] > y["score"]

    def push(self, item):
        a = self.a
        a.append(item)
        i = len(a) - 1
        while i > 0:
            parent = (i - 1) // 2
            self.comparisons += 1
            if self._before(a[i], a[parent]):
                a[i], a[parent] = a[parent], a[i]
                i = parent
            else:
                break

    def pop(self):
        a = self.a
        top = a[0]
        last = a.pop()
        if a:
            a[0] = last
            i, n = 0, len(a)
            while True:
                left, right, best = 2 * i + 1, 2 * i + 2, i
                if left < n:
                    self.comparisons += 1
                    if self._before(a[left], a[best]):
                        best = left
                if right < n:
                    self.comparisons += 1
                    if self._before(a[right], a[best]):
                        best = right
                if best == i:
                    break
                a[i], a[best] = a[best], a[i]
                i = best
        return top

    def snapshot(self):
        return [{"field_id": t["field_id"], "score": round(t["score"], 2)} for t in self.a]

    def __len__(self):
        return len(self.a)


# ── Phase 8: irrigation method ──────────────────────────────────────────────
def guidance(field, method):
    if field["soil"] == "Sandy soil":
        return "Use shorter, split cycles to reduce deep drainage loss."
    if field["soil"] == "Black soil":
        return "Use controlled cycles to avoid waterlogging in high-retention soil."
    if method["method"] == "Controlled flooding":
        return "Maintain level bunds and avoid unnecessary standing water."
    if method["method"] == "Drip":
        return "Inspect emitters and keep application concentrated near the root zone."
    return "Apply uniformly and check for runoff before extending the cycle."


def method_plan(field, method, water):
    hours = water / method["rate"] if method["rate"] > 0 else 0.0
    # Water that would be needed with plain flooding (60 % efficient) vs this method.
    field_water = water * method["efficiency"] / 100.0
    flood_equiv = field_water / 0.60
    return {
        "method": method["method"],
        "efficiency": method["efficiency"],
        "rate": method["rate"],
        "hours": hours,
        "guidance": guidance(field, method),
        "rationale": method["rationale"],
        "saving_vs_flood": max(0.0, flood_equiv - water),
    }


# ── Phase 7: dispatch queue + water-source allocation ───────────────────────
def allocate(order, sources):
    """`order` is the heap pop order. Builds a FIFO queue and assigns sources."""
    runtime = [dict(s, remaining=s["litres"], next_free=float(s["start"]), jobs=[]) for s in sorted(sources, key=lambda s: s["id"])]
    queue = deque(order)
    decisions = []
    allocations = {}
    while queue:
        task = queue.popleft()
        need = task["water"]
        candidates = []
        chosen = None
        for src in runtime:
            start = max(src["next_free"], float(src["start"]))
            duration = need / src["pump"]
            end = start + duration
            remaining = src["remaining"] - need
            cand = {"source_id": src["id"], "name": src["name"], "start": start, "end": end,
                    "remaining_after": remaining, "ok": False, "reason": ""}
            if not src["power"]:
                cand["reason"] = "Power not available"
            elif src["remaining"] < need:
                cand["reason"] = f"Only {src['remaining']:,.0f} L left"
            elif end > src["end"]:
                cand["reason"] = f"Would finish after {src['end']:02d}:00 window"
            else:
                cand["ok"] = True
                cand["reason"] = "Feasible"
                if (chosen is None or start < chosen["start"]
                        or (start == chosen["start"] and remaining < chosen["remaining_after"])
                        or (start == chosen["start"] and remaining == chosen["remaining_after"] and src["id"] < chosen["source_id"])):
                    chosen = cand
            candidates.append(cand)
        if chosen:
            src = next(s for s in runtime if s["id"] == chosen["source_id"])
            src["remaining"] -= need
            src["next_free"] = chosen["end"]
            src["jobs"].append({"field_id": task["field_id"], "start": chosen["start"], "end": chosen["end"], "litres": need})
            allocations[task["field_id"]] = chosen
        decisions.append({"field_id": task["field_id"], "water": need, "candidates": candidates,
                          "chosen": chosen["source_id"] if chosen else None,
                          "queue_after": [t["field_id"] for t in queue]})
    return allocations, runtime, decisions


def hour_label(h):
    hh = int(h)
    mm = int((h - hh) * 60 + 0.5)
    if mm == 60:
        hh, mm = hh + 1, 0
    return f"{hh:02d}:{mm:02d}"


# ── Phase 9: the integrated pipeline ────────────────────────────────────────
def run_pipeline(data, overrides=None):
    """`data` comes from storage.load_all(). `overrides` lets the What-if lab
    change inputs in memory without touching the CSV files."""
    overrides = overrides or {}
    crops, soils, methods = data["crops"], data["soils"], data["methods"]
    farmers, fields = data["farmers"], data["fields"]
    moisture_latest, forecast_latest = data["moisture"], data["forecasts"]
    sources = [dict(s) for s in data["sources"]]

    ov_m = {int(k): float(v) for k, v in (overrides.get("moisture") or {}).items()}
    ov_r = {int(k): float(v) for k, v in (overrides.get("rain") or {}).items()}
    ov_t = {int(k): float(v) for k, v in (overrides.get("temp") or {}).items()}
    ov_p = {int(k): bool(v) for k, v in (overrides.get("power") or {}).items()}
    ov_l = {int(k): float(v) for k, v in (overrides.get("litres") or {}).items()}
    for s in sources:
        if s["id"] in ov_p:
            s["power"] = ov_p[s["id"]]
        if s["id"] in ov_l:
            s["litres"] = ov_l[s["id"]]

    lookups = []           # hash-map lookups made while joining the data
    warnings = []
    rows = []
    heap = MaxHeap()
    heap_trace = []

    for fid in sorted(fields):
        field = fields[fid]
        farmer = farmers.get(field["farmer_id"])
        lookups.append({"map": "farmers", "key": field["farmer_id"], "hit": farmer is not None})
        crop = crops.get(field["crop"])
        lookups.append({"map": "crops", "key": field["crop"], "hit": crop is not None})
        soil = soils.get(field["soil"])
        lookups.append({"map": "soils", "key": field["soil"], "hit": soil is not None})
        reading = moisture_latest.get(fid)
        lookups.append({"map": "moisture", "key": fid, "hit": reading is not None})
        forecast = forecast_latest.get(fid)
        lookups.append({"map": "forecasts", "key": fid, "hit": forecast is not None})
        method = methods.get(field["crop"])
        lookups.append({"map": "methods", "key": field["crop"], "hit": method is not None})

        if not (crop and soil and method):
            warnings.append(f"Field {fid} references an unknown crop or soil and was skipped.")
            continue
        if not reading or not forecast:
            warnings.append(f"Field {fid} ({field['name']}) needs both a moisture reading and a weather forecast.")
            continue

        moisture = ov_m.get(fid, reading["value"])
        fc = dict(forecast)
        if fid in ov_r:
            fc["rain"] = ov_r[fid]
        if fid in ov_t:
            fc["temp"] = ov_t[fid]

        status = moisture_status(moisture, crop)
        advice, advice_reason = advisory(status, fc)
        w = water_requirement(field, crop, soil, moisture, fc, status)
        score, parts = priority(crop, fc, status, w["deficit"])
        m = method_plan(field, method, w["water"])

        row = {
            "field_id": fid, "field_name": field["name"], "crop": field["crop"], "soil": field["soil"],
            "area": field["area"], "state": field["state"], "district": field["district"],
            "farmer_id": field["farmer_id"], "farmer_name": farmer["name"] if farmer else "Unknown",
            "phone": farmer["phone"] if farmer else "",
            "moisture": moisture, "recorded_at": reading["recorded_at"],
            "crop_min": crop["min"], "crop_ideal": crop["ideal"], "crop_weight": crop["weight"],
            "soil_multiplier": soil["multiplier"], "soil_retention": soil["retention"],
            "status": status, "advice": advice, "advice_reason": advice_reason,
            "rain": fc["rain"], "temp": fc["temp"], "humidity": fc["humidity"], "window": fc["window"],
            "condition": fc["condition"], "weather_source": fc.get("source") or "CSV", "issued_at": fc["issued_at"],
            **w, "score": round(score, 4), "score_parts": parts, "method": m,
            "rank": None, "source_id": None, "source_name": None, "start": None, "end": None,
            "time_label": "Not needed" if w["water"] <= 0 else "Not allocated",
        }
        rows.append(row)
        if w["water"] > 0:
            heap.push({"field_id": fid, "score": score, "water": w["water"]})
            heap_trace.append({"op": "push", "field_id": fid, "score": round(score, 2), "heap": heap.snapshot()})

    order = []
    while len(heap):
        t = heap.pop()
        order.append(t)
        heap_trace.append({"op": "pop", "field_id": t["field_id"], "score": round(t["score"], 2), "heap": heap.snapshot()})

    by_id = {r["field_id"]: r for r in rows}
    for rank, t in enumerate(order, start=1):
        by_id[t["field_id"]]["rank"] = rank

    allocations, runtime, decisions = allocate(order, sources)
    for fid, a in allocations.items():
        r = by_id[fid]
        r.update(source_id=a["source_id"], source_name=a["name"], start=a["start"], end=a["end"],
                 time_label=f"{hour_label(a['start'])}-{hour_label(a['end'])}")

    demand = sum(r["water"] for r in rows)
    allocated = sum(r["water"] for r in rows if r["source_id"])
    summary = {
        "fields": len(rows),
        "safe": sum(r["status"] == "Safe" for r in rows),
        "needs": sum(r["status"] == "Needs Water" for r in rows),
        "critical": sum(r["status"] == "Critical" for r in rows),
        "tasks": len(order),
        "allocated_tasks": len(allocations),
        "demand": demand,
        "allocated": allocated,
        "unallocated": demand - allocated,
        "capacity": sum(s["litres"] for s in sources),
        "rain_saved": sum(r["credit"] for r in rows),
    }

    source_rows = [{
        "id": s["id"], "name": s["name"], "type": s["type"], "litres": s["litres"], "pump": s["pump"],
        "power_mode": s["power_mode"], "power": s["power"], "start": s["start"], "end": s["end"],
        "remaining": s["remaining"], "used": s["litres"] - s["remaining"], "jobs": s["jobs"],
    } for s in runtime]

    n = len(rows)
    complexity = [
        {"step": "Load CSVs into hash maps", "ds": "unordered_map / dict", "time": "O(n) total, O(1) avg per lookup", "detail": f"{len(lookups)} lookups for {n} fields"},
        {"step": "Status, advisory, water need", "ds": "linear scan", "time": "O(n)", "detail": f"{n} fields evaluated"},
        {"step": "Build priority heap", "ds": "binary max-heap", "time": "O(k log k)", "detail": f"{len(order)} pushes"},
        {"step": "Pop tasks in priority order", "ds": "binary max-heap", "time": "O(k log k)", "detail": f"{heap.comparisons} comparisons in total"},
        {"step": "Dispatch and allocate sources", "ds": "FIFO queue + greedy scan", "time": "O(k x s)", "detail": f"{len(order)} tasks x {len(sources)} sources"},
    ]

    return {
        "rows": rows,
        "summary": summary,
        "sources": source_rows,
        "dsa": {
            "lookups": lookups,
            "heap_trace": heap_trace,
            "pop_order": [t["field_id"] for t in order],
            "dispatch": decisions,
            "complexity": complexity,
            "heap_comparisons": heap.comparisons,
        },
        "warnings": warnings,
    }
