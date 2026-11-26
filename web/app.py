"""
Smart Crop-Based Irrigation System - web dashboard server.

Run from the project root:
    python web/app.py
then open http://localhost:5000

All decisions come from engine.py, which mirrors the C++ phases rule for rule.
If a compiled phase9_dashboard is present, /api/verify runs it with --json and
compares its schedule with the web engine field by field.
"""

import csv
import io
import json
import os
import subprocess
import sys
import urllib.parse
import urllib.request
from datetime import datetime

from flask import Flask, Response, jsonify, request, send_from_directory

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import engine  # noqa: E402
import storage  # noqa: E402
from storage import ValidationError  # noqa: E402

app = Flask(__name__, static_folder="static", static_url_path="")
ROOT = storage.ROOT
ALERT_LOG = os.path.join(ROOT, "web", "alert_log.json")
MAX_HIST = 12

DISTRICT_COORDS = {
    "Varanasi": (25.3176, 82.9739),
    "Akola": (20.7059, 77.0084),
    "Ludhiana": (30.9010, 75.8573),
    "Kolar": (13.1365, 78.1298),
    "Kota": (25.2138, 75.8648),
}


def ok(**extra):
    return jsonify({"ok": True, **extra})


def body():
    return request.get_json(silent=True) or {}


@app.errorhandler(ValidationError)
def on_validation(err):
    return jsonify({"ok": False, "error": str(err)}), 400


@app.errorhandler(Exception)
def on_error(err):
    code = getattr(err, "code", 500)
    if isinstance(code, int) and code < 500:
        return jsonify({"ok": False, "error": str(err)}), code
    app.logger.exception(err)
    return jsonify({"ok": False, "error": f"Server error: {err}"}), 500


def build_state(overrides=None):
    data = storage.load_all()
    result = engine.run_pipeline(data, overrides)
    result["catalog"] = {
        "farmers": sorted(data["farmers"].values(), key=lambda f: f["id"]),
        "fields": sorted(data["fields"].values(), key=lambda f: f["id"]),
        "crops": list(data["crops"].values()),
        "soils": list(data["soils"].values()),
        "methods": list(data["methods"].values()),
    }
    result["history"] = {
        "moisture": {str(k): v[-MAX_HIST:] for k, v in data["moisture_hist"].items()},
        "forecasts": {str(k): v[-MAX_HIST:] for k, v in data["forecast_hist"].items()},
    }
    result["version"] = storage.version()
    result["generated_at"] = datetime.now().strftime("%d %b %Y, %H:%M:%S")
    return result


# ── Read API ────────────────────────────────────────────────────────────────
@app.route("/")
def index():
    return send_from_directory(app.static_folder, "index.html")


@app.route("/api/state")
def api_state():
    return jsonify(build_state())


@app.route("/api/version")
def api_version():
    return jsonify({"version": storage.version()})


@app.route("/api/simulate", methods=["POST"])
def api_simulate():
    return jsonify(build_state(body().get("overrides")))


# ── Write API (each returns the fresh state so the UI updates in one round trip) ──
@app.route("/api/farmers", methods=["POST"])
def add_farmer():
    storage.save_farmer(body())
    return jsonify(build_state())


@app.route("/api/farmers/<int:fid>", methods=["PUT", "DELETE"])
def change_farmer(fid):
    if request.method == "DELETE":
        storage.delete_farmer(fid)
    else:
        storage.save_farmer(body(), fid)
    return jsonify(build_state())


@app.route("/api/fields", methods=["POST"])
def add_field():
    storage.save_field(body())
    return jsonify(build_state())


@app.route("/api/fields/<int:fid>", methods=["PUT", "DELETE"])
def change_field(fid):
    if request.method == "DELETE":
        storage.delete_field(fid)
    else:
        storage.save_field(body(), fid)
    return jsonify(build_state())


@app.route("/api/moisture", methods=["POST"])
def add_moisture():
    storage.add_reading(body())
    return jsonify(build_state())


@app.route("/api/weather", methods=["POST"])
def add_weather():
    storage.add_forecast(body())
    return jsonify(build_state())


@app.route("/api/sources/<int:sid>", methods=["PUT"])
def change_source(sid):
    storage.save_source(body(), sid)
    return jsonify(build_state())


@app.route("/api/apply_whatif", methods=["POST"])
def apply_whatif():
    """Save What-if lab values to the CSV files as new readings/forecasts."""
    ov = body().get("overrides") or {}
    data = storage.load_all()
    for fid, value in (ov.get("moisture") or {}).items():
        storage.add_reading({"field_id": fid, "moisture": value})
    rain, temp = ov.get("rain") or {}, ov.get("temp") or {}
    for fid in set(rain) | set(temp):
        cur = data["forecasts"].get(int(fid))
        if not cur:
            continue
        storage.add_forecast({"field_id": fid, "window": cur["window"], "rain": rain.get(fid, cur["rain"]),
                              "temp": temp.get(fid, cur["temp"]), "humidity": cur["humidity"],
                              "condition": "What-if scenario", "source": "Manual"})
    for sid, power in (ov.get("power") or {}).items():
        storage.save_source({"power": power}, int(sid))
    for sid, litres in (ov.get("litres") or {}).items():
        storage.save_source({"litres": litres}, int(sid))
    return jsonify(build_state())


@app.route("/api/reset_demo", methods=["POST"])
def reset_demo():
    storage.reset_demo()
    return jsonify(build_state())


# ── Live weather (Open-Meteo, free, no key) ─────────────────────────────────
def coords_for(district, state):
    if district in DISTRICT_COORDS:
        return DISTRICT_COORDS[district]
    q = urllib.parse.urlencode({"name": district, "count": 5, "country": "IN"})
    with urllib.request.urlopen(f"https://geocoding-api.open-meteo.com/v1/search?{q}", timeout=6) as r:
        results = json.loads(r.read()).get("results") or []
    results = [x for x in results if x.get("country_code") == "IN"] or results
    if not results:
        raise ValueError(f"Could not locate {district}")
    pick = next((x for x in results if state and state.lower() in (x.get("admin1") or "").lower()), results[0])
    DISTRICT_COORDS[district] = (pick["latitude"], pick["longitude"])
    return DISTRICT_COORDS[district]


def fetch_weather(district, state):
    lat, lon = coords_for(district, state)
    url = ("https://api.open-meteo.com/v1/forecast"
           f"?latitude={lat}&longitude={lon}"
           "&current=temperature_2m,relative_humidity_2m"
           "&daily=precipitation_sum,temperature_2m_max&forecast_days=1&timezone=Asia%2FKolkata")
    with urllib.request.urlopen(url, timeout=6) as r:
        d = json.loads(r.read())
    daily, cur = d.get("daily", {}), d.get("current", {})
    rain = float((daily.get("precipitation_sum") or [0])[0] or 0)
    temp = float((daily.get("temperature_2m_max") or [cur.get("temperature_2m", 30)])[0] or 30)
    hum = float(cur.get("relative_humidity_2m", 60) or 60)
    return {"rain": round(max(0.0, rain), 1), "temp": round(min(60.0, max(0.0, temp)), 1), "humidity": round(hum, 1)}


@app.route("/api/live_weather", methods=["POST"])
def live_weather():
    data = storage.load_all()
    wanted = body().get("field_id")
    results = []
    for fid, field in sorted(data["fields"].items()):
        if wanted is not None and int(wanted) != fid:
            continue
        try:
            w = fetch_weather(field["district"], field["state"])
            storage.add_forecast({"field_id": fid, "window": 24, **w, "condition": "Live forecast",
                                  "source": "Open-Meteo"})
            results.append({"field_id": fid, "ok": True, **w})
        except Exception as e:  # offline, timeout, unknown district...
            results.append({"field_id": fid, "ok": False, "error": str(e)})
    state = build_state()
    state["live_results"] = results
    return jsonify(state)


# ── C++ cross-check and tests ───────────────────────────────────────────────
def find_cpp_binary(base="phase9_dashboard"):
    """Finds a compiled C++ program. Prefers a CMake build of the current source on
    Linux/macOS, and the ready-built .exe files on Windows."""
    names = [base + ".exe", base]
    dirs = [ROOT, os.path.join(ROOT, "bin"), os.path.join(ROOT, "build"),
            os.path.join(ROOT, "build", "Release"), os.path.join(ROOT, "build", "Debug")]
    for d in dirs:
        for n in names:
            p = os.path.join(d, n)
            if os.path.isfile(p) and os.access(p, os.X_OK):
                if n.endswith(".exe") and os.name != "nt":
                    continue
                return p
    return None


# Which phase produces each value that is compared.
PHASE_CHECKS = [
    (3, "status", lambda c, w: c["status"] == w["status"]),
    (4, "advice", lambda c, w: c.get("advice") is None or c["advice"] == w["advice"]),
    (5, "water", lambda c, w: abs(c["water"] - w["water"]) <= 0.5 and abs(c.get("credit", w["credit"]) - w["credit"]) <= 0.5),
    (6, "priority", lambda c, w: abs(c["score"] - w["score"]) <= 0.01 and (c["rank"] or None) == w["rank"]),
    (7, "source", lambda c, w: (c["source_id"] or None) == w["source_id"] and (
        not w["source_id"] or (abs(c["start"] - w["start"]) <= 0.01 and abs(c["end"] - w["end"]) <= 0.01))),
    (8, "method", lambda c, w: c["method"] == w["method"]["method"] and abs(c.get("runtime", w["method"]["hours"]) - w["method"]["hours"]) <= 0.001),
]


@app.route("/api/verify")
def verify():
    exe = find_cpp_binary()
    if not exe:
        return jsonify({"available": False, "message": "Compile src/phase9_dashboard.cpp to enable the C++ cross-check."})
    rel = os.path.relpath(exe, ROOT)
    try:
        out = subprocess.run([exe, "--json"], cwd=ROOT, capture_output=True, text=True, timeout=10)
    except Exception as e:
        return jsonify({"available": True, "match": False, "binary": rel, "message": f"Could not run the C++ pipeline: {e}"})
    if out.returncode != 0:
        return jsonify({"available": True, "match": False, "binary": rel,
                        "message": (out.stderr or out.stdout).strip() or "C++ pipeline failed"})
    try:
        cpp = json.loads(out.stdout)
    except json.JSONDecodeError:
        return jsonify({"available": True, "match": False, "binary": rel,
                        "message": "This C++ build is older and has no --json mode. Rebuild phase9_dashboard."})
    web = {r["field_id"]: r for r in engine.run_pipeline(storage.load_all())["rows"]}
    checks = []
    phase_ok = {ph: True for ph, _, _ in PHASE_CHECKS}
    for c in cpp["rows"]:
        w = web.get(c["field_id"])
        if not w:
            checks.append({"field_id": c["field_id"], "match": False, "diffs": ["missing in web engine"], "phases": {}})
            continue
        phases = {}
        for ph, name, test in PHASE_CHECKS:
            good = bool(test(c, w))
            phases[ph] = good
            phase_ok[ph] = phase_ok[ph] and good
        diffs = [name for ph, name, _ in PHASE_CHECKS if not phases[ph]]
        checks.append({"field_id": c["field_id"], "match": not diffs, "diffs": diffs, "phases": phases, "cpp": c})
    match = bool(checks) and all(x["match"] for x in checks) and len(cpp["rows"]) == len(web)
    return jsonify({"available": True, "match": match, "binary": rel, "checks": checks, "phase_ok": phase_ok,
                    "cpp_phases": cpp.get("phases"), "cpp_summary": cpp.get("summary"),
                    "message": f"C++ pipeline and web agree on all {len(checks)} fields, phases 3-8"
                    if match else "C++ and web results differ"})


@app.route("/api/tests", methods=["POST"])
def run_tests():
    """Runs the compiled C++ test programs and returns their output."""
    results = []
    for name in ["phase10_system_tests", "pipeline_tests"]:
        exe = find_cpp_binary(name)
        if not exe:
            results.append({"name": name, "available": False, "passed": False, "output": "Not built yet. Run build_windows.bat."})
            continue
        try:
            out = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True, timeout=20)
            results.append({"name": name, "available": True, "passed": out.returncode == 0,
                            "binary": os.path.relpath(exe, ROOT), "output": (out.stdout + out.stderr).strip()})
        except Exception as e:
            results.append({"name": name, "available": True, "passed": False, "output": str(e)})
    return ok(results=results)


# ── Farmer alerts (simulated SMS) ───────────────────────────────────────────
def load_alerts():
    try:
        with open(ALERT_LOG, encoding="utf-8") as f:
            data = json.load(f)
            return data if isinstance(data, list) else []
    except (OSError, ValueError):
        return []


def alert_text(r, lang):
    kl = round(r["water"] / 1000, 1)
    when = r["time_label"] if r["source_id"] else "time to be confirmed"
    src = r["source_name"] or "no free source yet"
    if lang == "hi":
        stat = {"Critical": "गंभीर", "Needs Water": "पानी की ज़रूरत", "Safe": "सुरक्षित"}[r["status"]]
        when_hi = r["time_label"] if r["source_id"] else "जल्द तय होगा"
        src_hi = r["source_name"] or "अभी कोई स्रोत खाली नहीं"
        if r["water"] <= 0:
            return f"नमस्ते {r['farmer_name']} जी, खेत '{r['field_name']}' की नमी {r['moisture']:g}% है ({stat})। आज सिंचाई की ज़रूरत नहीं है।"
        return (f"नमस्ते {r['farmer_name']} जी, खेत '{r['field_name']}' ({r['crop']}) की नमी {r['moisture']:g}% है ({stat})। "
                f"{kl} kL पानी {r['method']['method']} से दें। स्रोत: {src_hi}, समय: {when_hi}।")
    if r["water"] <= 0:
        return f"Hello {r['farmer_name']}, '{r['field_name']}' is at {r['moisture']:g}% moisture ({r['status']}). No irrigation needed today."
    return (f"Hello {r['farmer_name']}, '{r['field_name']}' ({r['crop']}) is at {r['moisture']:g}% moisture ({r['status']}). "
            f"{r['advice']}: {kl} kL by {r['method']['method']} from {src}, {when}.")


@app.route("/api/alerts", methods=["GET"])
def get_alerts():
    return jsonify(load_alerts())


@app.route("/api/alerts/preview")
def preview_alerts():
    lang = request.args.get("lang", "en")
    rows = engine.run_pipeline(storage.load_all())["rows"]
    return jsonify([{"field_id": r["field_id"], "farmer_name": r["farmer_name"], "phone": r["phone"],
                     "status": r["status"], "text": alert_text(r, lang)} for r in rows])


@app.route("/api/alerts/send", methods=["POST"])
def send_alerts():
    d = body()
    lang = d.get("lang", "en")
    only = d.get("field_id")
    rows = engine.run_pipeline(storage.load_all())["rows"]
    log = load_alerts()
    sent = 0
    for r in rows:
        if only is not None and int(only) != r["field_id"]:
            continue
        if only is None and r["water"] <= 0:
            continue
        log.insert(0, {"timestamp": datetime.now().strftime("%Y-%m-%d %H:%M:%S"), "field_id": r["field_id"],
                       "farmer_name": r["farmer_name"], "phone": r["phone"], "status": r["status"],
                       "lang": lang, "message": alert_text(r, lang)})
        sent += 1
    with open(ALERT_LOG, "w", encoding="utf-8") as f:
        json.dump(log[:100], f, ensure_ascii=False, indent=2)
    return ok(sent=sent, alerts=log[:100])


@app.route("/api/alerts/clear", methods=["POST"])
def clear_alerts():
    with open(ALERT_LOG, "w", encoding="utf-8") as f:
        f.write("[]")
    return ok(alerts=[])


# ── Report export (same columns as `phase9_dashboard --export-report`) ──────
@app.route("/api/export_report")
def export_report():
    rows = engine.run_pipeline(storage.load_all())["rows"]
    buf = io.StringIO()
    w = csv.writer(buf)
    w.writerow(["rank", "field_id", "field_name", "crop", "soil", "moisture_status", "moisture_percent", "rainfall_mm",
                "max_temperature_c", "water_litres", "priority_score", "method", "source_id", "start_time", "end_time"])
    for r in rows:
        w.writerow([r["rank"] or 0, r["field_id"], r["field_name"], r["crop"], r["soil"], r["status"], f"{r['moisture']:g}",
                    f"{r['rain']:g}", f"{r['temp']:g}", f"{r['water']:.0f}", f"{r['score']:.2f}", r["method"]["method"],
                    r["source_id"] or 0, engine.hour_label(r["start"]) if r["source_id"] else "",
                    engine.hour_label(r["end"]) if r["source_id"] else ""])
    name = f"irrigation_report_{datetime.now():%Y%m%d_%H%M}.csv"
    return Response(buf.getvalue(), mimetype="text/csv", headers={"Content-Disposition": f"attachment; filename={name}"})


if __name__ == "__main__":
    port = int(os.environ.get("PORT", "5000"))
    print("\n  Smart Crop Irrigation dashboard")
    print(f"  Open http://localhost:{port} in your browser  (press Ctrl+C to stop)\n")
    app.run(host="127.0.0.1", port=port, debug=False, threaded=True)
