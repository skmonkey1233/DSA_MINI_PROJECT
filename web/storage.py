"""
CSV storage shared with the C++ programs.

The C++ phases read the same files in data/, so every write here keeps their
exact column layout, never writes commas inside a value (the C++ reader splits
on commas), and removes dependent rows when a field is deleted (the C++ loaders
reject readings for unknown fields).
"""

import csv
import os
import shutil
import threading
from datetime import datetime

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = os.path.join(ROOT, "data")
SEED = os.path.join(DATA, "demo_seed")
LOCK = threading.RLock()

HEADERS = {
    "farmers.csv": ["farmer_id", "farmer_name", "phone", "state", "district"],
    "fields.csv": ["field_id", "farmer_id", "field_name", "crop_name", "soil_type", "area_hectares", "state", "district"],
    "soil_moisture_readings.csv": ["field_id", "recorded_at", "soil_moisture_percent"],
    "weather_forecasts.csv": ["field_id", "issued_at", "forecast_window_hours", "expected_rainfall_mm",
                              "maximum_temperature_c", "humidity_percent", "monsoon_condition", "source"],
    "water_sources.csv": ["source_id", "source_name", "source_type", "available_water_litres", "pump_capacity_lph",
                          "power_mode", "power_available", "available_start_hour", "available_end_hour"],
}
EDITABLE = list(HEADERS)
MAX_FORECASTS_PER_FIELD = 6
MAX_READINGS_PER_FIELD = 12


class ValidationError(ValueError):
    pass


def clean(value, label="value", required=True, limit=60):
    text = " ".join(str(value if value is not None else "").replace(",", " ").split())[:limit]
    if required and not text:
        raise ValidationError(f"{label} is required")
    return text


def num(value, label, lo=None, hi=None, integer=False):
    try:
        v = int(str(value).strip()) if integer else float(str(value).strip())
    except (TypeError, ValueError):
        raise ValidationError(f"{label} must be a {'whole ' if integer else ''}number")
    if (lo is not None and v < lo) or (hi is not None and v > hi):
        raise ValidationError(f"{label} must be between {lo} and {hi}")
    return v


def fmt(v):
    if isinstance(v, float) and v.is_integer():
        return str(int(v))
    if isinstance(v, float):
        return f"{round(v, 2):g}"
    return str(v)


def now_stamp():
    return datetime.now().strftime("%Y-%m-%dT%H:%M:%S")


def path(name):
    return os.path.join(DATA, name)


def read(name):
    with open(path(name), newline="", encoding="utf-8") as f:
        return [{(k or "").strip(): (v or "").strip() for k, v in r.items()} for r in csv.DictReader(f)]


def write(name, rows):
    header = HEADERS[name]
    tmp = path(name) + ".tmp"
    with open(tmp, "w", newline="", encoding="utf-8") as f:
        f.write(",".join(header) + "\n")
        for r in rows:
            f.write(",".join(clean(r.get(h, ""), h, required=False, limit=120) for h in header) + "\n")
    os.replace(tmp, path(name))


def version():
    """Changes whenever any data file changes (also edits made outside the app)."""
    parts = []
    for name in EDITABLE + ["crop_profiles.csv", "soil_profiles.csv", "irrigation_method_profiles.csv"]:
        try:
            st = os.stat(path(name))
            parts.append(f"{st.st_mtime_ns}:{st.st_size}")
        except OSError:
            parts.append("x")
    return "|".join(parts)


# ── Loading ─────────────────────────────────────────────────────────────────
def load_all():
    with LOCK:
        crops = {r["crop_name"]: {
            "name": r["crop_name"], "season": r["season"], "min": float(r["min_moisture_percent"]),
            "ideal": float(r["ideal_moisture_percent"]), "weight": float(r["priority_weight"]),
            "method": r["irrigation_method"], "note": r["india_note"]} for r in read("crop_profiles.csv")}
        soils = {r["soil_type"]: {
            "name": r["soil_type"], "retention": float(r["water_retention_factor"]),
            "multiplier": float(r["irrigation_multiplier"]), "note": r["india_note"]} for r in read("soil_profiles.csv")}
        methods = {r["crop_name"]: {
            "crop": r["crop_name"], "method": r["recommended_method"], "efficiency": float(r["application_efficiency_percent"]),
            "rate": float(r["application_rate_lph"]), "rationale": r["india_rationale"]} for r in read("irrigation_method_profiles.csv")}
        farmers = {int(r["farmer_id"]): {
            "id": int(r["farmer_id"]), "name": r["farmer_name"], "phone": r["phone"], "state": r["state"],
            "district": r["district"]} for r in read("farmers.csv")}
        fields = {int(r["field_id"]): {
            "id": int(r["field_id"]), "farmer_id": int(r["farmer_id"]), "name": r["field_name"], "crop": r["crop_name"],
            "soil": r["soil_type"], "area": float(r["area_hectares"]), "state": r["state"], "district": r["district"]}
            for r in read("fields.csv")}

        moisture, moisture_hist = {}, {}
        for r in read("soil_moisture_readings.csv"):
            fid = int(r["field_id"])
            rec = {"recorded_at": r["recorded_at"], "value": float(r["soil_moisture_percent"])}
            moisture_hist.setdefault(fid, []).append(rec)
            if fid not in moisture or rec["recorded_at"] >= moisture[fid]["recorded_at"]:
                moisture[fid] = rec

        forecasts, forecast_hist = {}, {}
        for r in read("weather_forecasts.csv"):
            fid = int(r["field_id"])
            rec = {"issued_at": r["issued_at"], "window": int(r["forecast_window_hours"]),
                   "rain": float(r["expected_rainfall_mm"]), "temp": float(r["maximum_temperature_c"]),
                   "humidity": float(r["humidity_percent"]), "condition": r["monsoon_condition"],
                   "source": r.get("source") or "Manual / CSV"}
            forecast_hist.setdefault(fid, []).append(rec)
            if fid not in forecasts or rec["issued_at"] >= forecasts[fid]["issued_at"]:
                forecasts[fid] = rec

        sources = [{
            "id": int(r["source_id"]), "name": r["source_name"], "type": r["source_type"],
            "litres": float(r["available_water_litres"]), "pump": float(r["pump_capacity_lph"]),
            "power_mode": r["power_mode"], "power": r["power_available"] == "Yes",
            "start": int(r["available_start_hour"]), "end": int(r["available_end_hour"])} for r in read("water_sources.csv")]

        return {"crops": crops, "soils": soils, "methods": methods, "farmers": farmers, "fields": fields,
                "moisture": moisture, "moisture_hist": moisture_hist, "forecasts": forecasts,
                "forecast_hist": forecast_hist, "sources": sources}


# ── Farmers ─────────────────────────────────────────────────────────────────
def _farmer_row(d, fid):
    phone = clean(d.get("phone"), "Phone")
    if not phone.isdigit() or len(phone) != 10:
        raise ValidationError("Phone must be 10 digits")
    return {"farmer_id": fid, "farmer_name": clean(d.get("name"), "Name"), "phone": phone,
            "state": clean(d.get("state"), "State"), "district": clean(d.get("district"), "District")}


def save_farmer(d, farmer_id=None):
    with LOCK:
        rows = read("farmers.csv")
        if farmer_id is None:
            new_id = max([int(r["farmer_id"]) for r in rows] + [0]) + 1
            rows.append(_farmer_row(d, new_id))
            write("farmers.csv", rows)
            return new_id
        for i, r in enumerate(rows):
            if int(r["farmer_id"]) == farmer_id:
                rows[i] = _farmer_row(d, farmer_id)
                write("farmers.csv", rows)
                return farmer_id
        raise ValidationError("Farmer not found")


def delete_farmer(farmer_id):
    with LOCK:
        if any(int(r["farmer_id"]) == farmer_id for r in read("fields.csv")):
            raise ValidationError("This farmer still owns fields. Delete or reassign those fields first.")
        rows = [r for r in read("farmers.csv") if int(r["farmer_id"]) != farmer_id]
        write("farmers.csv", rows)


# ── Fields ──────────────────────────────────────────────────────────────────
def save_field(d, field_id=None):
    with LOCK:
        data = load_all()
        farmer_id = num(d.get("farmer_id"), "Farmer", integer=True)
        if farmer_id not in data["farmers"]:
            raise ValidationError("Choose an existing farmer")
        crop = clean(d.get("crop"), "Crop")
        soil = clean(d.get("soil"), "Soil")
        if crop not in data["crops"]:
            raise ValidationError("Unknown crop")
        if soil not in data["soils"]:
            raise ValidationError("Unknown soil type")
        farmer = data["farmers"][farmer_id]
        rows = read("fields.csv")
        new_id = field_id if field_id is not None else max([int(r["field_id"]) for r in rows] + [100]) + 1
        row = {"field_id": new_id, "farmer_id": farmer_id, "field_name": clean(d.get("name"), "Field name"),
               "crop_name": crop, "soil_type": soil, "area_hectares": fmt(num(d.get("area"), "Area (ha)", 0.01, 1000)),
               "state": clean(d.get("state") or farmer["state"], "State"),
               "district": clean(d.get("district") or farmer["district"], "District")}
        if field_id is None:
            # A new field must arrive with its first moisture reading and forecast,
            # otherwise the C++ dashboard would refuse the data set.
            m = num(d.get("moisture"), "Soil moisture", 0, 100)
            rain = num(d.get("rain", 0), "Rainfall", 0, 500)
            temp = num(d.get("temp", 30), "Max temperature", 0, 60)
            hum = num(d.get("humidity", 60), "Humidity", 0, 100)
            rows.append(row)
            write("fields.csv", rows)
            _append_reading(new_id, m)
            _append_forecast(new_id, 24, rain, temp, hum, "Manual entry", "Manual")
            return new_id
        for i, r in enumerate(rows):
            if int(r["field_id"]) == field_id:
                rows[i] = row
                write("fields.csv", rows)
                return field_id
        raise ValidationError("Field not found")


def delete_field(field_id):
    with LOCK:
        write("fields.csv", [r for r in read("fields.csv") if int(r["field_id"]) != field_id])
        write("soil_moisture_readings.csv", [r for r in read("soil_moisture_readings.csv") if int(r["field_id"]) != field_id])
        write("weather_forecasts.csv", [r for r in read("weather_forecasts.csv") if int(r["field_id"]) != field_id])


# ── Moisture readings and forecasts ─────────────────────────────────────────
def _trim(rows, key, stamp, limit):
    out, counts = [], {}
    for r in sorted(rows, key=lambda r: r[stamp], reverse=True):
        fid = r[key]
        counts[fid] = counts.get(fid, 0) + 1
        if counts[fid] <= limit:
            out.append(r)
    # keep chronological order: C++ phases reject an older reading after a newer one
    return sorted(out, key=lambda r: (r[stamp], int(r[key])))


def _append_reading(field_id, value):
    rows = read("soil_moisture_readings.csv")
    rows.append({"field_id": field_id, "recorded_at": now_stamp(), "soil_moisture_percent": fmt(float(value))})
    write("soil_moisture_readings.csv", _trim(rows, "field_id", "recorded_at", MAX_READINGS_PER_FIELD))


def _append_forecast(field_id, window, rain, temp, humidity, condition, source):
    rows = read("weather_forecasts.csv")
    rows.append({"field_id": field_id, "issued_at": now_stamp(), "forecast_window_hours": int(window),
                 "expected_rainfall_mm": fmt(float(rain)), "maximum_temperature_c": fmt(float(temp)),
                 "humidity_percent": fmt(float(humidity)), "monsoon_condition": clean(condition, "Condition"),
                 "source": clean(source, "Source")})
    write("weather_forecasts.csv", _trim(rows, "field_id", "issued_at", MAX_FORECASTS_PER_FIELD))


def add_reading(d):
    with LOCK:
        fid = num(d.get("field_id"), "Field", integer=True)
        if fid not in load_all()["fields"]:
            raise ValidationError("Unknown field")
        _append_reading(fid, num(d.get("moisture"), "Soil moisture", 0, 100))
        return fid


def add_forecast(d, source="Manual"):
    with LOCK:
        fid = num(d.get("field_id"), "Field", integer=True)
        if fid not in load_all()["fields"]:
            raise ValidationError("Unknown field")
        _append_forecast(fid, num(d.get("window", 24), "Forecast window", 1, 168, integer=True),
                         num(d.get("rain"), "Rainfall", 0, 500), num(d.get("temp"), "Max temperature", 0, 60),
                         num(d.get("humidity"), "Humidity", 0, 100),
                         d.get("condition") or "Manual entry", d.get("source") or source)
        return fid


# ── Water sources ───────────────────────────────────────────────────────────
def save_source(d, source_id):
    with LOCK:
        rows = read("water_sources.csv")
        for r in rows:
            if int(r["source_id"]) == source_id:
                if "power" in d:
                    r["power_available"] = "Yes" if d["power"] else "No"
                if "litres" in d:
                    r["available_water_litres"] = fmt(num(d["litres"], "Available water", 0, 10_000_000))
                if "pump" in d:
                    r["pump_capacity_lph"] = fmt(num(d["pump"], "Pump capacity", 1, 1_000_000))
                if "start" in d or "end" in d:
                    s = num(d.get("start", r["available_start_hour"]), "Start hour", 0, 23, integer=True)
                    e = num(d.get("end", r["available_end_hour"]), "End hour", 1, 24, integer=True)
                    if s >= e:
                        raise ValidationError("Start hour must be before end hour")
                    r["available_start_hour"], r["available_end_hour"] = s, e
                write("water_sources.csv", rows)
                return source_id
        raise ValidationError("Source not found")


# ── Demo reset ──────────────────────────────────────────────────────────────
def reset_demo():
    with LOCK:
        for name in EDITABLE:
            src = os.path.join(SEED, name)
            if os.path.exists(src):
                shutil.copyfile(src, path(name))
