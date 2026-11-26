# Smart Crop-Based Irrigation System

A decision-support system for Indian farms. It combines crop needs, soil type, live soil-moisture readings and weather forecasts to decide **which field to irrigate first, with how much water, from which pump, at what time, and by which method**.

The core is written in **C++17** as nine **connected** phases: `include/irrigation_core.hpp` holds one function per phase, and each phase takes the previous phases' output as its input (hash maps → max-heap priority queue → FIFO dispatch queue). A **web dashboard** (Python + Flask) runs the same rules on the same CSV files, shows every step visually, and cross-checks itself against the compiled C++ program.

## Quick start on Windows

1. Install Python 3 from python.org (tick **Add python.exe to PATH**).
2. Double-click **`run_dashboard.bat`** in the project folder. It installs Flask the first time, starts the server and opens <http://localhost:5000>.
3. Keep the black window open while presenting. Close it to stop.

Manual start from a terminal in the project folder:

```powershell
python -m pip install -r web\requirements.txt
python web\app.py
```

### C++ programs

Ready-built Windows programs are in `bin\`. Run them **from the project folder** so they find `data\`:

```powershell
bin\phase9_dashboard.exe                   # runs phases 1 -> 9, each feeding the next
bin\phase9_dashboard.exe --phase 6         # runs phases 1-6 and shows what phase 6 hands on
bin\phase9_dashboard.exe --export-report   # also writes daily_irrigation_report.csv
bin\phase10_system_tests.exe               # 5 rule tests
bin\pipeline_tests.exe                     # 8 tests of the connected pipeline
```

To rebuild everything with MinGW g++, double-click **`build_windows.bat`** (it also refreshes `phase9_dashboard.exe` in the project root, which the dashboard uses for its C++ cross-check). With CMake:

```powershell
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

## The dashboard

The sidebar follows the project's phases, one page each, in order:

| Page | What it shows | DSA |
| --- | --- | --- |
| **1 Crop & Soil Dataset** | crop, soil and method profiles | `unordered_map<string, Profile>` |
| **2 Farmers & Fields** | add, edit, delete farmers and fields; hash-bucket view and lookup stepper | `unordered_map<int, Field>` |
| **3 Soil-Moisture Monitoring** | record sensor readings; status vs crop thresholds | latest reading per key |
| **4 Weather Advisory** | edit forecasts, fetch live weather, advisory per field | rule table |
| **5 Water Requirement** | gross water, rain credit and litres per field | O(n) scan |
| **6 Priority Scheduler** | animated max-heap (push / sift-up / pop / sift-down) and score breakdown | `priority_queue` |
| **7 Water Sources & Pumps** | dispatch-queue walk-through, pump timeline, pump power and stored water | `queue` + greedy |
| **8 Irrigation Methods** | method, runtime and water saved vs flooding | hash lookup |
| **9 Integrated Dashboard** | KPIs, how the phases connect, fields in priority order, timeline | joins every phase |
| **10 Tests & Verification** | runs the C++ tests, phase-by-phase C++ cross-check, complexity table | |

Every phase page starts with a **Receives → uses → Passes on** strip and ends with buttons to the previous and next phase, plus the C++ command for the same step. Two tools sit below the phases: **What-if Lab** (sliders that re-plan instantly without saving) and **Farmer Alerts** (SMS-style advisories in English and Hindi).

Click any field anywhere to open its **decision chain**: farmer → crop & soil → moisture → weather → water formula → priority score → pump choice → method.

Everything is connected: every change is written to the CSV files in `data\`, the whole pipeline runs again, changed fields flash, and a message says what moved. The page re-reads the CSVs every 3 seconds, so even an edit made in Excel shows up. The **C++ engine agrees** chip runs `phase9_dashboard --json` after every change and checks phases 3–8 field by field.

The **reset** button (circular arrow, top right) restores the original demo data from `data\demo_seed\`. Live weather needs internet; offline, the existing forecasts are kept.

### Suggested demo (5 minutes)

1. **Phase 9 Dashboard**: walk the "How the phases connect" strip left to right; point out Kota Maize is waiting because no pump has 127.4 kL left.
2. Click **Next** from **Phase 1** through **Phase 8**, reading each page's Receives → Passes on strip. On **Phase 6** press Play to watch the heap; on **Phase 7** step through the queue.
3. On **Phase 3**, drop Kota Maize's moisture to 40% and save: it turns Critical, jumps to rank #1 in Phase 6, and the message shows every change.
4. **What-if Lab**: turn off Canal Outlet A power. Rice loses its slot and the timeline re-plans.
5. **Phase 10**: press Run tests (13 tests pass) and show the C++ cross-check table.
6. Reset the demo data at the end.

## How it works

```text
Phase 1 loadDataset()        crop/soil/method maps ─┐
Phase 2 loadRegistry()       farmers + fields ◄─────┘ (validated against Phase 1)
Phase 3 monitorMoisture()    status + deficit      ◄── Phase 1 thresholds, Phase 2 fields
Phase 4 adviseWeather()      forecast + advice     ◄── Phase 3 status
Phase 5 calculateWater()     litres per field      ◄── Phases 1, 3, 4
Phase 6 scheduleByPriority() max-heap order        ◄── Phases 3, 4, 5
Phase 7 allocateSources()    pump + time slot      ◄── Phase 6 order through a FIFO queue
Phase 8 recommendMethods()   method + runtime      ◄── Phase 1 profiles, Phase 5 litres
Phase 9 buildDashboard()     one row per field     ◄── Phases 2-8
```

`runPipeline()` in `include/irrigation_core.hpp` calls these in order. The standalone `phase1`–`phase8` programs remain as interactive, menu-driven demos of each phase.

* **Hash maps** (`unordered_map`): farmers, fields, crops, soils, methods, latest moisture and latest forecast are each looked up in O(1) average time.
* **Max-heap** (`priority_queue`): score = deficit × crop weight × 10, +100 if critical, +2 per °C above 30, minus up to 30 points for rain within 24 h (non-critical only). Ties go to the lower field ID.
* **Queue** (`queue`): tasks leave the heap in priority order and are served first in, first out. Each takes the source with the earliest feasible start, then the least water left, then the lowest ID, respecting stored water, pump rate, power and the operating window.

`web/engine.py` mirrors the C++ rules exactly; `web/storage.py` keeps the CSV format the C++ programs expect (no commas inside values, readings in time order, a field's readings removed with the field).

## Project layout

```text
data/                  CSV data shared by C++ and the web app (demo_seed/ = reset copy)
include/               shared C++ structs
include/irrigation_core.hpp  the connected pipeline: one function per phase
src/phase1..8_*.cpp    interactive programs for each phase
src/phase9_dashboard.cpp  runs the whole pipeline (--phase N, --json, --export-report)
tests/                 phase10_system_tests (5) + pipeline_tests (8)
bin/                   ready-built Windows .exe files
web/app.py             Flask server and API
web/engine.py          decision engine (Python mirror of phases 3-9, with DSA trace)
web/storage.py         CSV reading/writing and validation
web/static/index.html  the dashboard (no internet needed, no external libraries)
run_dashboard.bat      one-click start on Windows
build_windows.bat      rebuild all C++ programs with g++
```

## Phase 1: Crop and Soil Dataset

Validated CSV profiles for five Indian crops (rice, wheat, maize, cotton, tomato across Kharif, Rabi, Zaid and year-round seasons) and four soils (black, red, alluvial, sandy). Every later phase reads these profiles. `crop_profiles.csv` stores minimum/ideal moisture, crop priority weight and the recommended method; `soil_profiles.csv` stores water retention and an irrigation multiplier (a larger multiplier means more water for the same deficit).

Two India-focused reference datasets are in `data/external/` (crop statistics and the 2024-25 Soil Health Card summary); see [`data/external/SOURCES.md`](data/external/SOURCES.md) for sources and licences.

## Phase 2: Farmer and Field Management

Phase 2 adds farmer and field records, associates every field with one crop and one soil profile, and validates all relationships on startup.

- Farmers and fields are stored in `unordered_map` containers for average O(1) lookup by ID.
- Crop and soil profiles are also loaded into hash maps, so invalid crop or soil references are rejected.
- The interactive menu can list, search, and add farmers and fields. Additions apply to the running session; CSV persistence will be added later if required.

The included `farmers.csv` and `fields.csv` provide five sample farms across Uttar Pradesh, Maharashtra, Punjab, Karnataka, and Rajasthan.

## Phase 3: Soil-Moisture Monitoring

Phase 3 evaluates the newest reading for every field against its crop's moisture thresholds.

- `Safe`: moisture is at or above the crop's ideal threshold.
- `Needs Water`: moisture is below the ideal threshold but is still at or above the minimum threshold.
- `Critical`: moisture is below the crop's minimum threshold.

`soil_moisture_readings.csv` stores timestamped readings. The program uses an `unordered_map` keyed by field ID to retain the most recent value, supports dashboard and critical-only views, and accepts session-only new readings through the menu.

## Phase 4: Weather and Monsoon Advisory

Phase 4 combines the latest soil-moisture reading with a local weather forecast for each field.

- Critical moisture always results in **Irrigate immediately**.
- For a field that needs water, at least 10 mm forecast within 24 hours results in **Postpone for rain**.
- A 38°C-or-higher forecast with less than 5 mm rain results in **Irrigate soon: heat alert**.
- A safe field receives **Monitor only**; other fields needing water receive **Schedule irrigation**.

`weather_forecasts.csv` stores simulated monsoon-aware forecasts. The interactive program supports all-field, action-only, and per-field advisory views, plus session-only forecast updates.

## Phase 5: Water Requirement Calculation

Phase 5 calculates a recommended irrigation volume for every field.

```text
Gross water = moisture deficit (%) × field area (ha) × 10,000 L × soil irrigation multiplier
Forecast rainfall volume = expected rain (mm) × field area (ha) × 10,000 L × 0.75
Recommended water = max(0, gross water − rainfall credit)
```

The 75% rainfall factor represents runoff, evaporation, and uneven field absorption. For a critical field, rainfall credit is not applied because it requires immediate irrigation. The program displays a complete per-field calculation and the total recommended water volume.

## Phase 6: Priority-Based Irrigation Scheduler

Phase 6 builds the daily irrigation order with a C++ `priority_queue` (max heap). Only fields with a positive Phase 5 water requirement are scheduled.

```text
Priority score = (moisture deficit × crop priority × 10)
               + critical-moisture boost
               + heat-stress boost
               − near-term rainfall penalty
```

- Critical fields receive a 100-point boost and no rainfall penalty.
- Every degree above 30°C adds two points.
- Forecast rain within 24 hours reduces the score for non-critical fields, up to 30 points.
- After the max heap determines the order, tasks are placed into a FIFO `queue` that represents pump dispatch.

## Phase 7: Water Source and Pump Management

Phase 7 allocates the Phase 6 priority tasks to feasible water sources: a borewell, rainwater-harvesting tank, or canal outlet. Every source specifies available water, pump capacity, power type, power availability, and operating hours.

For each task, the system checks that one source can supply the complete volume before its power window ends. It selects the source with the earliest feasible start; a best-fit remaining-water rule resolves ties. Source water and pump availability are updated after every allocation, so the plan never exceeds the recorded supply or source-specific pump window.

The module displays source status, the resource-aware irrigation plan, and any tasks that cannot be allocated.

## Phase 8: Crop-Wise Irrigation Method Recommendations

Phase 8 recommends an irrigation application method for every registered crop and estimates the run time from the Phase 5 water volume.

- Rice: controlled flooding with level-bund guidance.
- Wheat and maize: sprinkler irrigation.
- Cotton and tomato: drip irrigation.

The method-profile dataset also stores estimated application efficiency and a nominal application rate. The module validates that each method profile agrees with the crop profile, shows the crop- and soil-specific operating guidance, and highlights only the fields that currently require water.

## Phase 9: Integrated Dashboard and Report

Phase 9 consolidates every previous decision into one console dashboard: field moisture status, weather inputs, calculated water volume, priority rank, selected water source and time window, plus irrigation method. It also displays total water demand and source water remaining after allocation.

Run the dashboard with `--export-report` to generate a CSV that can be opened in Excel or attached to the project report.

## Phase 10: Testing and Future Integration

Phase 10 adds five automated C++ system tests that verify critical-moisture behavior, rain postponement, priority-queue ordering, limited-water allocation, and pump unavailability.

The next production integrations are documented in [docs/future_integration.md](docs/future_integration.md): live IMD/API weather through an adapter, IoT soil sensors, controlled pumps/valves, farmer notifications, and database-backed persistence.
