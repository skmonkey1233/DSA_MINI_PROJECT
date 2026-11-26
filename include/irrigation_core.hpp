#pragma once
// ─────────────────────────────────────────────────────────────────────────────
// Smart Crop-Based Irrigation System: the connected pipeline.
//
// Every phase is one function. Each phase takes the OUTPUT of the phases before
// it and returns its own output, so the phases form one chain:
//
//   Phase 1  loadDataset()        crop / soil / method profiles      (hash maps)
//   Phase 2  loadRegistry()       farmers + fields, validated        (hash maps)
//   Phase 3  monitorMoisture()    latest reading + status per field  (hash map)
//   Phase 4  adviseWeather()      latest forecast + advisory         (hash map)
//   Phase 5  calculateWater()     litres needed per field            (linear scan)
//   Phase 6  scheduleByPriority() max-heap -> priority order + queue (priority_queue, queue)
//   Phase 7  allocateSources()    FIFO dispatch -> pump + time slot  (queue, greedy)
//   Phase 8  recommendMethods()   method + runtime per field         (hash lookup)
//   Phase 9  buildDashboard()     one row per field with everything
//
// runPipeline() calls them in order. phase9_dashboard.cpp prints the result,
// tests/pipeline_tests.cpp checks it, and the web dashboard compares its own
// numbers with it field by field.
// ─────────────────────────────────────────────────────────────────────────────

#include "irrigation_models.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace irrigation {

// ── Shared constants (identical to the standalone phase programs) ──────────
constexpr double kLitresPerHectarePerMoisturePercent = 10000.0;
constexpr double kLitresPerHectarePerRainfallMm = 10000.0;
constexpr double kEffectiveRainfallFactor = 0.75;
constexpr double kCriticalBoost = 100.0;
constexpr double kTemperatureBaselineC = 30.0;
constexpr double kTemperatureScorePerDegree = 2.0;
constexpr double kRainPenaltyPerMm = 1.5;
constexpr double kMaximumRainPenalty = 30.0;
constexpr double kSufficientRainfallMm = 10.0;
constexpr int kRainSoonHours = 24;
constexpr double kHeatAlertTemperatureC = 38.0;
constexpr double kLowRainfallMm = 5.0;

struct DataPaths {
    std::string crops = "data/crop_profiles.csv";
    std::string soils = "data/soil_profiles.csv";
    std::string methods = "data/irrigation_method_profiles.csv";
    std::string farmers = "data/farmers.csv";
    std::string fields = "data/fields.csv";
    std::string moisture = "data/soil_moisture_readings.csv";
    std::string forecasts = "data/weather_forecasts.csv";
    std::string sources = "data/water_sources.csv";
};

// ── Small CSV helpers ───────────────────────────────────────────────────────
inline std::string trim(const std::string& value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char c) { return std::isspace(c) != 0; });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char c) { return std::isspace(c) != 0; }).base();
    return first >= last ? "" : std::string(first, last);
}

inline std::vector<std::vector<std::string>> readCsv(const std::string& path, std::size_t columns, std::size_t optionalExtra = 0) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Cannot open " + path);
    std::string line;
    std::getline(input, line);  // header
    std::vector<std::vector<std::string>> rows;
    int lineNumber = 1;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        std::vector<std::string> cells;
        std::stringstream stream(line);
        std::string cell;
        while (std::getline(stream, cell, ',')) cells.push_back(trim(cell));
        if (cells.size() < columns || cells.size() > columns + optionalExtra) {
            throw std::runtime_error("Unexpected column count in " + path + " on line " + std::to_string(lineNumber));
        }
        rows.push_back(std::move(cells));
    }
    return rows;
}

inline int toInt(const std::string& value) {
    std::size_t used = 0;
    const int result = std::stoi(value, &used);
    if (used != value.size()) throw std::runtime_error("Invalid whole number: " + value);
    return result;
}

inline double toDouble(const std::string& value) {
    std::size_t used = 0;
    const double result = std::stod(value, &used);
    if (used != value.size()) throw std::runtime_error("Invalid number: " + value);
    return result;
}

// ── Phase 1: crop and soil dataset ──────────────────────────────────────────
struct Dataset {
    std::unordered_map<std::string, CropProfile> crops;
    std::unordered_map<std::string, SoilProfile> soils;
    std::unordered_map<std::string, IrrigationMethodProfile> methods;
};

inline Dataset loadDataset(const DataPaths& paths) {
    Dataset out;
    for (const auto& r : readCsv(paths.crops, 7)) {
        CropProfile crop{r[0], r[1], toDouble(r[2]), toDouble(r[3]), toDouble(r[4]), r[5], r[6]};
        if (crop.name.empty() || crop.minimumMoisturePercent < 0 || crop.minimumMoisturePercent >= crop.idealMoisturePercent ||
            crop.idealMoisturePercent > 100 || crop.priorityWeight <= 0 || !out.crops.emplace(crop.name, crop).second) {
            throw std::runtime_error("Phase 1: invalid crop profile " + crop.name);
        }
    }
    for (const auto& r : readCsv(paths.soils, 4)) {
        SoilProfile soil{r[0], toDouble(r[1]), toDouble(r[2]), r[3]};
        if (soil.name.empty() || soil.waterRetentionFactor <= 0 || soil.waterRetentionFactor > 1 || soil.irrigationMultiplier <= 0 ||
            !out.soils.emplace(soil.name, soil).second) {
            throw std::runtime_error("Phase 1: invalid soil profile " + soil.name);
        }
    }
    for (const auto& r : readCsv(paths.methods, 5)) {
        IrrigationMethodProfile method{r[0], r[1], toDouble(r[2]), toDouble(r[3]), r[4]};
        const auto crop = out.crops.find(method.cropName);
        if (crop == out.crops.end() || crop->second.irrigationMethod != method.method || method.applicationEfficiencyPercent <= 0 ||
            method.applicationEfficiencyPercent > 100 || method.applicationRateLitresPerHour <= 0 ||
            !out.methods.emplace(method.cropName, method).second) {
            throw std::runtime_error("Phase 1: invalid irrigation method profile " + method.cropName);
        }
    }
    return out;
}

// ── Phase 2: farmers and fields (uses Phase 1 to validate crop/soil links) ──
struct Registry {
    std::unordered_map<int, Farmer> farmers;
    std::unordered_map<int, Field> fields;
    std::vector<int> fieldIds;  // sorted, for stable output
};

inline Registry loadRegistry(const DataPaths& paths, const Dataset& dataset) {
    Registry out;
    for (const auto& r : readCsv(paths.farmers, 5)) {
        Farmer farmer{toInt(r[0]), r[1], r[2], r[3], r[4]};
        if (farmer.id <= 0 || farmer.name.empty() || !out.farmers.emplace(farmer.id, farmer).second) {
            throw std::runtime_error("Phase 2: invalid farmer " + r[0]);
        }
    }
    for (const auto& r : readCsv(paths.fields, 8)) {
        Field field{toInt(r[0]), toInt(r[1]), r[2], r[3], r[4], toDouble(r[5]), r[6], r[7]};
        if (field.id <= 0 || field.areaHectares <= 0 || !out.farmers.count(field.farmerId) || !dataset.crops.count(field.cropName) ||
            !dataset.soils.count(field.soilType) || !out.fields.emplace(field.id, field).second) {
            throw std::runtime_error("Phase 2: invalid field " + r[0]);
        }
        out.fieldIds.push_back(field.id);
    }
    std::sort(out.fieldIds.begin(), out.fieldIds.end());
    return out;
}

// ── Phase 3: soil-moisture monitoring (uses Phase 1 thresholds, Phase 2 fields) ──
enum class MoistureStatus { Safe, NeedsWater, Critical };

inline const char* statusText(MoistureStatus status) {
    return status == MoistureStatus::Safe ? "Safe" : status == MoistureStatus::Critical ? "Critical" : "Needs Water";
}

struct MoistureState {
    SoilMoistureReading reading;
    MoistureStatus status{};
    double deficitPercent{};
};

struct MoistureReport {
    std::unordered_map<int, MoistureState> byField;
};

inline MoistureStatus classify(double moisture, const CropProfile& crop) {
    if (moisture >= crop.idealMoisturePercent) return MoistureStatus::Safe;
    if (moisture < crop.minimumMoisturePercent) return MoistureStatus::Critical;
    return MoistureStatus::NeedsWater;
}

inline MoistureReport monitorMoisture(const DataPaths& paths, const Dataset& dataset, const Registry& registry) {
    std::unordered_map<int, SoilMoistureReading> latest;
    for (const auto& r : readCsv(paths.moisture, 3)) {
        SoilMoistureReading reading{toInt(r[0]), r[1], toDouble(r[2])};
        if (!registry.fields.count(reading.fieldId) || reading.recordedAt.empty() || reading.moisturePercent < 0 ||
            reading.moisturePercent > 100) {
            throw std::runtime_error("Phase 3: invalid moisture reading for field " + r[0]);
        }
        auto found = latest.find(reading.fieldId);
        if (found == latest.end() || reading.recordedAt >= found->second.recordedAt) latest[reading.fieldId] = reading;
    }
    MoistureReport out;
    for (int id : registry.fieldIds) {
        const auto found = latest.find(id);
        if (found == latest.end()) throw std::runtime_error("Phase 3: field " + std::to_string(id) + " has no moisture reading");
        const CropProfile& crop = dataset.crops.at(registry.fields.at(id).cropName);
        const double moisture = found->second.moisturePercent;
        out.byField[id] = {found->second, classify(moisture, crop), std::max(0.0, crop.idealMoisturePercent - moisture)};
    }
    return out;
}

// ── Phase 4: weather advisory (uses Phase 3 status) ─────────────────────────
struct WeatherState {
    WeatherForecast forecast;
    std::string advice;
};

struct WeatherReport {
    std::unordered_map<int, WeatherState> byField;
};

inline std::string adviceFor(MoistureStatus status, const WeatherForecast& forecast) {
    const bool rainSoon = forecast.forecastWindowHours <= kRainSoonHours && forecast.expectedRainfallMm >= kSufficientRainfallMm;
    const bool hotAndDry = forecast.maximumTemperatureC >= kHeatAlertTemperatureC && forecast.expectedRainfallMm < kLowRainfallMm;
    if (status == MoistureStatus::Critical) return "Irrigate immediately";
    if (status == MoistureStatus::Safe) return "Monitor only";
    if (rainSoon) return "Postpone for rain";
    if (hotAndDry) return "Irrigate soon (heat alert)";
    return "Schedule irrigation";
}

inline WeatherReport adviseWeather(const DataPaths& paths, const Registry& registry, const MoistureReport& moisture) {
    std::unordered_map<int, WeatherForecast> latest;
    // The web app may add an 8th "source" column; it is optional.
    for (const auto& r : readCsv(paths.forecasts, 7, 1)) {
        WeatherForecast f{toInt(r[0]), r[1], toInt(r[2]), toDouble(r[3]), toDouble(r[4]), toDouble(r[5]), r[6]};
        if (!registry.fields.count(f.fieldId) || f.issuedAt.empty() || f.forecastWindowHours <= 0 || f.forecastWindowHours > 168 ||
            f.expectedRainfallMm < 0 || f.maximumTemperatureC < 0 || f.maximumTemperatureC > 60 || f.humidityPercent < 0 ||
            f.humidityPercent > 100) {
            throw std::runtime_error("Phase 4: invalid forecast for field " + r[0]);
        }
        auto found = latest.find(f.fieldId);
        if (found == latest.end() || f.issuedAt >= found->second.issuedAt) latest[f.fieldId] = f;
    }
    WeatherReport out;
    for (int id : registry.fieldIds) {
        const auto found = latest.find(id);
        if (found == latest.end()) throw std::runtime_error("Phase 4: field " + std::to_string(id) + " has no forecast");
        out.byField[id] = {found->second, adviceFor(moisture.byField.at(id).status, found->second)};
    }
    return out;
}

// ── Phase 5: water requirement (uses Phases 1-4) ────────────────────────────
struct WaterReport {
    std::unordered_map<int, WaterRequirement> byField;
    double totalLitres{};
};

inline WaterReport calculateWater(const Dataset& dataset, const Registry& registry, const MoistureReport& moisture,
                                  const WeatherReport& weather) {
    WaterReport out;
    for (int id : registry.fieldIds) {
        const Field& field = registry.fields.at(id);
        const SoilProfile& soil = dataset.soils.at(field.soilType);
        const MoistureState& m = moisture.byField.at(id);
        const WeatherForecast& f = weather.byField.at(id).forecast;
        const double gross = m.deficitPercent * field.areaHectares * kLitresPerHectarePerMoisturePercent * soil.irrigationMultiplier;
        const double rain = f.expectedRainfallMm * field.areaHectares * kLitresPerHectarePerRainfallMm * kEffectiveRainfallFactor;
        const double credit = m.status == MoistureStatus::Critical ? 0.0 : std::min(gross, rain);
        const double recommended = m.status == MoistureStatus::Safe ? 0.0 : std::max(0.0, gross - credit);
        out.byField[id] = {id, m.deficitPercent, gross, rain, credit, recommended};
        out.totalLitres += recommended;
    }
    return out;
}

// ── Phase 6: priority scheduler (max-heap over Phase 5 tasks) ───────────────
struct HigherPriority {  // "a has lower priority than b" for std::priority_queue
    bool operator()(const IrrigationTask& a, const IrrigationTask& b) const {
        if (a.priorityScore == b.priorityScore) return a.fieldId > b.fieldId;
        return a.priorityScore < b.priorityScore;
    }
};

struct PrioritySchedule {
    std::vector<IrrigationTask> order;            // heap pop order (rank 1 first)
    std::unordered_map<int, double> scoreByField;  // every field, even safe ones
    std::unordered_map<int, int> rankByField;
};

inline double priorityScore(const CropProfile& crop, const MoistureState& m, const WeatherForecast& f, std::string* reason = nullptr) {
    double score = m.deficitPercent * crop.priorityWeight * 10.0;
    std::string why = "Moisture deficit and crop importance";
    if (m.status == MoistureStatus::Critical) {
        score += kCriticalBoost;
        why = "Critical moisture boost + crop importance";
    }
    const double heat = std::max(0.0, f.maximumTemperatureC - kTemperatureBaselineC) * kTemperatureScorePerDegree;
    score += heat;
    if (heat > 0) why += " + heat stress";
    if (m.status != MoistureStatus::Critical && f.forecastWindowHours <= 24) {
        const double penalty = std::min(kMaximumRainPenalty, f.expectedRainfallMm * kRainPenaltyPerMm);
        score -= penalty;
        if (penalty > 0) why += " - near-term rain";
    }
    if (reason) *reason = why;
    return std::max(0.0, score);
}

inline PrioritySchedule scheduleByPriority(const Dataset& dataset, const Registry& registry, const MoistureReport& moisture,
                                           const WeatherReport& weather, const WaterReport& water) {
    std::priority_queue<IrrigationTask, std::vector<IrrigationTask>, HigherPriority> heap;
    PrioritySchedule out;
    for (int id : registry.fieldIds) {
        const MoistureState& m = moisture.byField.at(id);
        std::string reason;
        const double score = priorityScore(dataset.crops.at(registry.fields.at(id).cropName), m, weather.byField.at(id).forecast, &reason);
        out.scoreByField[id] = score;
        const double litres = water.byField.at(id).recommendedWaterLitres;
        if (litres > 0) heap.push({id, litres, score, statusText(m.status), reason});  // O(log k)
    }
    while (!heap.empty()) {  // O(log k) per pop
        out.order.push_back(heap.top());
        out.rankByField[heap.top().fieldId] = static_cast<int>(out.order.size());
        heap.pop();
    }
    return out;
}

// ── Phase 7: water sources and pumps (FIFO dispatch of the Phase 6 order) ───
struct SourceRuntime {
    WaterSource source;
    double remainingWaterLitres{};
    double nextAvailableHour{};
};

struct ResourcePlan {
    std::vector<IrrigationAllocation> allocations;
    std::vector<IrrigationTask> unallocated;
    std::vector<SourceRuntime> sources;
    std::unordered_map<int, IrrigationAllocation> byField;
};

inline std::vector<WaterSource> loadSources(const DataPaths& paths) {
    std::vector<WaterSource> out;
    std::unordered_set<int> ids;
    for (const auto& r : readCsv(paths.sources, 9)) {
        if (r[6] != "Yes" && r[6] != "No") throw std::runtime_error("Phase 7: power must be Yes or No");
        WaterSource s{toInt(r[0]), r[1], r[2], toDouble(r[3]), toDouble(r[4]), r[5], r[6] == "Yes", toInt(r[7]), toInt(r[8])};
        if (s.id <= 0 || s.availableWaterLitres < 0 || s.pumpCapacityLitresPerHour <= 0 || s.availableStartHour < 0 ||
            s.availableEndHour > 24 || s.availableStartHour >= s.availableEndHour || !ids.insert(s.id).second) {
            throw std::runtime_error("Phase 7: invalid water source " + r[0]);
        }
        out.push_back(s);
    }
    return out;
}

inline ResourcePlan allocateSources(const PrioritySchedule& schedule, const std::vector<WaterSource>& sources) {
    ResourcePlan plan;
    for (const WaterSource& s : sources) plan.sources.push_back({s, s.availableWaterLitres, static_cast<double>(s.availableStartHour)});
    std::sort(plan.sources.begin(), plan.sources.end(), [](const SourceRuntime& a, const SourceRuntime& b) { return a.source.id < b.source.id; });

    std::queue<IrrigationTask> dispatch;
    for (const IrrigationTask& task : schedule.order) dispatch.push(task);

    while (!dispatch.empty()) {
        const IrrigationTask task = dispatch.front();
        dispatch.pop();
        int chosen = -1;
        double chosenStart = 0, chosenRemaining = 0;
        for (std::size_t i = 0; i < plan.sources.size(); ++i) {  // greedy: earliest start, then best fit
            const SourceRuntime& s = plan.sources[i];
            if (!s.source.powerAvailable || s.remainingWaterLitres < task.recommendedWaterLitres) continue;
            const double start = std::max(s.nextAvailableHour, static_cast<double>(s.source.availableStartHour));
            if (start + task.recommendedWaterLitres / s.source.pumpCapacityLitresPerHour > s.source.availableEndHour) continue;
            const double remaining = s.remainingWaterLitres - task.recommendedWaterLitres;
            if (chosen < 0 || start < chosenStart || (start == chosenStart && remaining < chosenRemaining) ||
                (start == chosenStart && remaining == chosenRemaining && s.source.id < plan.sources[static_cast<std::size_t>(chosen)].source.id)) {
                chosen = static_cast<int>(i);
                chosenStart = start;
                chosenRemaining = remaining;
            }
        }
        if (chosen < 0) {
            plan.unallocated.push_back(task);
            continue;
        }
        SourceRuntime& s = plan.sources[static_cast<std::size_t>(chosen)];
        const double end = chosenStart + task.recommendedWaterLitres / s.source.pumpCapacityLitresPerHour;
        const IrrigationAllocation a{task.fieldId, s.source.id, task.recommendedWaterLitres, chosenStart, end};
        plan.allocations.push_back(a);
        plan.byField[task.fieldId] = a;
        s.remainingWaterLitres -= task.recommendedWaterLitres;
        s.nextAvailableHour = end;
    }
    return plan;
}

// ── Phase 8: irrigation method (uses Phase 1 profiles and Phase 5 litres) ───
struct MethodPlan {
    IrrigationMethodProfile profile;
    double runtimeHours{};
};

struct MethodReport {
    std::unordered_map<int, MethodPlan> byField;
};

inline MethodReport recommendMethods(const Dataset& dataset, const Registry& registry, const WaterReport& water) {
    MethodReport out;
    for (int id : registry.fieldIds) {
        const IrrigationMethodProfile& m = dataset.methods.at(registry.fields.at(id).cropName);
        out.byField[id] = {m, water.byField.at(id).recommendedWaterLitres / m.applicationRateLitresPerHour};
    }
    return out;
}

// ── Phase 9: the integrated dashboard rows ──────────────────────────────────
struct DashboardRow {
    Field field;
    MoistureState moisture;
    WeatherState weather;
    WaterRequirement water;
    double priorityScore{};
    int rank{};               // 0 = not scheduled (no water needed)
    bool allocated{};
    IrrigationAllocation allocation;
    MethodPlan method;
};

struct PipelineResult {
    Dataset dataset;
    Registry registry;
    MoistureReport moisture;
    WeatherReport weather;
    WaterReport water;
    PrioritySchedule schedule;
    ResourcePlan resources;
    MethodReport methods;
    std::vector<DashboardRow> rows;  // sorted by field ID
};

inline std::vector<DashboardRow> buildDashboard(const PipelineResult& p) {
    std::vector<DashboardRow> rows;
    for (int id : p.registry.fieldIds) {
        DashboardRow row;
        row.field = p.registry.fields.at(id);
        row.moisture = p.moisture.byField.at(id);
        row.weather = p.weather.byField.at(id);
        row.water = p.water.byField.at(id);
        row.priorityScore = p.schedule.scoreByField.at(id);
        const auto rank = p.schedule.rankByField.find(id);
        row.rank = rank == p.schedule.rankByField.end() ? 0 : rank->second;
        const auto alloc = p.resources.byField.find(id);
        row.allocated = alloc != p.resources.byField.end();
        if (row.allocated) row.allocation = alloc->second;
        row.method = p.methods.byField.at(id);
        rows.push_back(row);
    }
    return rows;
}

// Runs every phase in order; each one receives the previous phases' output.
inline PipelineResult runPipeline(const DataPaths& paths = DataPaths{}) {
    PipelineResult p;
    p.dataset = loadDataset(paths);                                                     // Phase 1
    p.registry = loadRegistry(paths, p.dataset);                                        // Phase 2
    p.moisture = monitorMoisture(paths, p.dataset, p.registry);                         // Phase 3
    p.weather = adviseWeather(paths, p.registry, p.moisture);                           // Phase 4
    p.water = calculateWater(p.dataset, p.registry, p.moisture, p.weather);             // Phase 5
    p.schedule = scheduleByPriority(p.dataset, p.registry, p.moisture, p.weather, p.water);  // Phase 6
    p.resources = allocateSources(p.schedule, loadSources(paths));                      // Phase 7
    p.methods = recommendMethods(p.dataset, p.registry, p.water);                       // Phase 8
    p.rows = buildDashboard(p);                                                         // Phase 9
    return p;
}

}  // namespace irrigation
