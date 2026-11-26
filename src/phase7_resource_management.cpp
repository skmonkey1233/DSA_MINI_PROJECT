#include "irrigation_models.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <queue>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

constexpr double kLitresPerHectarePerMoisturePercent = 10000.0;
constexpr double kLitresPerHectarePerRainfallMm = 10000.0;
constexpr double kEffectiveRainfallFactor = 0.75;
constexpr double kCriticalBoost = 100.0;
constexpr double kTemperatureBaselineC = 30.0;
constexpr double kTemperatureScorePerDegree = 2.0;
constexpr double kRainPenaltyPerMm = 1.5;
constexpr double kMaximumRainPenalty = 30.0;

enum class MoistureStatus { Safe, NeedsWater, Critical };

struct HigherPriority {
    bool operator()(const IrrigationTask& left, const IrrigationTask& right) const {
        if (left.priorityScore == right.priorityScore) return left.fieldId > right.fieldId;
        return left.priorityScore < right.priorityScore;
    }
};

struct SourceRuntime {
    WaterSource source;
    double remainingWaterLitres{};
    double nextAvailableHour{};
};

struct ResourcePlan {
    std::vector<IrrigationAllocation> allocations;
    std::vector<IrrigationTask> unallocatedTasks;
    std::vector<SourceRuntime> sourceStates;
};

std::string trim(const std::string& value) {
    const auto first = std::find_if_not(value.begin(), value.end(), [](unsigned char character) {
        return std::isspace(character) != 0;
    });
    const auto last = std::find_if_not(value.rbegin(), value.rend(), [](unsigned char character) {
        return std::isspace(character) != 0;
    }).base();
    return first >= last ? "" : std::string(first, last);
}

std::vector<std::string> splitCsvLine(const std::string& line) {
    std::vector<std::string> cells;
    std::stringstream stream(line);
    std::string cell;
    while (std::getline(stream, cell, ',')) cells.push_back(trim(cell));
    return cells;
}

int toInt(const std::string& value, const std::string& name, int lineNumber) {
    try {
        size_t consumed = 0;
        const int number = std::stoi(value, &consumed);
        if (consumed != value.size()) throw std::invalid_argument("extra characters");
        return number;
    } catch (const std::exception&) {
        throw std::runtime_error("Invalid " + name + " on line " + std::to_string(lineNumber));
    }
}

double toDouble(const std::string& value, const std::string& name, int lineNumber) {
    try {
        size_t consumed = 0;
        const double number = std::stod(value, &consumed);
        if (consumed != value.size()) throw std::invalid_argument("extra characters");
        return number;
    } catch (const std::exception&) {
        throw std::runtime_error("Invalid " + name + " on line " + std::to_string(lineNumber));
    }
}

bool toYesNo(const std::string& value, int lineNumber) {
    if (value == "Yes") return true;
    if (value == "No") return false;
    throw std::runtime_error("Expected Yes or No for power availability on line " + std::to_string(lineNumber));
}

std::ifstream openCsv(const std::string& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("Cannot open " + path);
    std::string header;
    std::getline(input, header);
    if (header.empty()) throw std::runtime_error("Missing header in " + path);
    return input;
}

std::unordered_map<std::string, CropProfile> loadCrops(const std::string& path) {
    auto input = openCsv(path);
    std::unordered_map<std::string, CropProfile> crops;
    std::string line;
    int lineNumber = 1;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        const auto cells = splitCsvLine(line);
        if (cells.size() != 7) throw std::runtime_error("Expected 7 columns in " + path + " on line " + std::to_string(lineNumber));
        CropProfile crop{cells[0], cells[1], toDouble(cells[2], "minimum moisture", lineNumber),
                         toDouble(cells[3], "ideal moisture", lineNumber), toDouble(cells[4], "priority weight", lineNumber),
                         cells[5], cells[6]};
        if (crop.name.empty() || crop.minimumMoisturePercent < 0 || crop.idealMoisturePercent > 100 ||
            crop.minimumMoisturePercent >= crop.idealMoisturePercent || crop.priorityWeight <= 0 ||
            !crops.emplace(crop.name, crop).second) {
            throw std::runtime_error("Invalid or duplicate crop profile on line " + std::to_string(lineNumber));
        }
    }
    return crops;
}

std::unordered_map<std::string, SoilProfile> loadSoils(const std::string& path) {
    auto input = openCsv(path);
    std::unordered_map<std::string, SoilProfile> soils;
    std::string line;
    int lineNumber = 1;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        const auto cells = splitCsvLine(line);
        if (cells.size() != 4) throw std::runtime_error("Expected 4 columns in " + path + " on line " + std::to_string(lineNumber));
        SoilProfile soil{cells[0], toDouble(cells[1], "water retention", lineNumber),
                         toDouble(cells[2], "irrigation multiplier", lineNumber), cells[3]};
        if (soil.name.empty() || soil.waterRetentionFactor <= 0 || soil.waterRetentionFactor > 1 ||
            soil.irrigationMultiplier <= 0 || !soils.emplace(soil.name, soil).second) {
            throw std::runtime_error("Invalid or duplicate soil profile on line " + std::to_string(lineNumber));
        }
    }
    return soils;
}

std::unordered_map<int, Field> loadFields(const std::string& path,
                                          const std::unordered_map<std::string, CropProfile>& crops,
                                          const std::unordered_map<std::string, SoilProfile>& soils) {
    auto input = openCsv(path);
    std::unordered_map<int, Field> fields;
    std::string line;
    int lineNumber = 1;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        const auto cells = splitCsvLine(line);
        if (cells.size() != 8) throw std::runtime_error("Expected 8 columns in " + path + " on line " + std::to_string(lineNumber));
        Field field{toInt(cells[0], "field ID", lineNumber), toInt(cells[1], "farmer ID", lineNumber), cells[2], cells[3],
                    cells[4], toDouble(cells[5], "area", lineNumber), cells[6], cells[7]};
        if (field.id <= 0 || field.areaHectares <= 0 || field.name.empty() || crops.find(field.cropName) == crops.end() ||
            soils.find(field.soilType) == soils.end() || !fields.emplace(field.id, field).second) {
            throw std::runtime_error("Invalid or duplicate field on line " + std::to_string(lineNumber));
        }
    }
    return fields;
}

std::vector<WaterSource> loadWaterSources(const std::string& path) {
    auto input = openCsv(path);
    std::vector<WaterSource> sources;
    std::unordered_map<int, bool> seenIds;
    std::string line;
    int lineNumber = 1;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        const auto cells = splitCsvLine(line);
        if (cells.size() != 9) throw std::runtime_error("Expected 9 columns in " + path + " on line " + std::to_string(lineNumber));
        WaterSource source{toInt(cells[0], "source ID", lineNumber), cells[1], cells[2],
                           toDouble(cells[3], "available water", lineNumber), toDouble(cells[4], "pump capacity", lineNumber),
                           cells[5], toYesNo(cells[6], lineNumber), toInt(cells[7], "start hour", lineNumber),
                           toInt(cells[8], "end hour", lineNumber)};
        if (source.id <= 0 || source.name.empty() || source.type.empty() || source.availableWaterLitres < 0 ||
            source.pumpCapacityLitresPerHour <= 0 || source.powerMode.empty() || source.availableStartHour < 0 ||
            source.availableEndHour > 24 || source.availableStartHour >= source.availableEndHour || seenIds[source.id]) {
            throw std::runtime_error("Invalid or duplicate water source on line " + std::to_string(lineNumber));
        }
        seenIds[source.id] = true;
        sources.push_back(source);
    }
    return sources;
}

class ResourceManager {
public:
    ResourceManager(std::unordered_map<int, Field> fields, std::unordered_map<std::string, CropProfile> crops,
                    std::unordered_map<std::string, SoilProfile> soils, std::vector<WaterSource> sources)
        : fields_(std::move(fields)), crops_(std::move(crops)), soils_(std::move(soils)), sources_(std::move(sources)) {}

    void loadMoisture(const std::string& path) {
        auto input = openCsv(path);
        std::string line;
        int lineNumber = 1;
        while (std::getline(input, line)) {
            ++lineNumber;
            if (trim(line).empty()) continue;
            const auto cells = splitCsvLine(line);
            if (cells.size() != 3) throw std::runtime_error("Expected 3 columns in " + path + " on line " + std::to_string(lineNumber));
            recordMoisture({toInt(cells[0], "field ID", lineNumber), cells[1], toDouble(cells[2], "soil moisture", lineNumber)});
        }
    }

    void loadForecasts(const std::string& path) {
        auto input = openCsv(path);
        std::string line;
        int lineNumber = 1;
        while (std::getline(input, line)) {
            ++lineNumber;
            if (trim(line).empty()) continue;
            const auto cells = splitCsvLine(line);
            // Forecast rows may carry an optional trailing "source" column written by the web app.
            if (cells.size() != 7 && cells.size() != 8) throw std::runtime_error("Expected 7 or 8 columns in " + path + " on line " + std::to_string(lineNumber));
            recordForecast({toInt(cells[0], "field ID", lineNumber), cells[1], toInt(cells[2], "forecast window", lineNumber),
                            toDouble(cells[3], "rainfall", lineNumber), toDouble(cells[4], "maximum temperature", lineNumber),
                            toDouble(cells[5], "humidity", lineNumber), cells[6]});
        }
    }

    ResourcePlan buildPlan() const {
        std::priority_queue<IrrigationTask, std::vector<IrrigationTask>, HigherPriority> priorityTasks;
        for (const auto& [id, field] : fields_) {
            const IrrigationTask task = makeTask(field);
            if (task.recommendedWaterLitres > 0) priorityTasks.push(task);
        }

        ResourcePlan plan;
        for (const WaterSource& source : sources_) {
            plan.sourceStates.push_back({source, source.availableWaterLitres, static_cast<double>(source.availableStartHour)});
        }
        std::sort(plan.sourceStates.begin(), plan.sourceStates.end(), [](const SourceRuntime& left, const SourceRuntime& right) {
            return left.source.id < right.source.id;
        });

        while (!priorityTasks.empty()) {
            const IrrigationTask task = priorityTasks.top();
            priorityTasks.pop();
            const int sourceIndex = selectSource(task, plan.sourceStates);
            if (sourceIndex < 0) {
                plan.unallocatedTasks.push_back(task);
                continue;
            }

            SourceRuntime& runtime = plan.sourceStates[static_cast<std::size_t>(sourceIndex)];
            const double start = std::max(runtime.nextAvailableHour, static_cast<double>(runtime.source.availableStartHour));
            const double duration = task.recommendedWaterLitres / runtime.source.pumpCapacityLitresPerHour;
            const double end = start + duration;
            plan.allocations.push_back({task.fieldId, runtime.source.id, task.recommendedWaterLitres, start, end});
            runtime.remainingWaterLitres -= task.recommendedWaterLitres;
            runtime.nextAvailableHour = end;
        }
        return plan;
    }

    const Field* findField(int fieldId) const {
        const auto found = fields_.find(fieldId);
        return found == fields_.end() ? nullptr : &found->second;
    }

private:
    void validateField(int fieldId) const {
        if (fields_.find(fieldId) == fields_.end()) throw std::runtime_error("Unknown field ID " + std::to_string(fieldId));
    }

    void recordMoisture(const SoilMoistureReading& reading) {
        validateField(reading.fieldId);
        if (reading.recordedAt.empty() || reading.moisturePercent < 0 || reading.moisturePercent > 100) {
            throw std::runtime_error("Invalid moisture reading.");
        }
        const auto existing = moisture_.find(reading.fieldId);
        if (existing != moisture_.end() && reading.recordedAt < existing->second.recordedAt) {
            throw std::runtime_error("Cannot replace a moisture reading with an older timestamp.");
        }
        moisture_[reading.fieldId] = reading;
    }

    void recordForecast(const WeatherForecast& forecast) {
        validateField(forecast.fieldId);
        if (forecast.issuedAt.empty() || forecast.forecastWindowHours <= 0 || forecast.forecastWindowHours > 168 ||
            forecast.expectedRainfallMm < 0 || forecast.maximumTemperatureC < 0 || forecast.maximumTemperatureC > 60 ||
            forecast.humidityPercent < 0 || forecast.humidityPercent > 100 || forecast.monsoonCondition.empty()) {
            throw std::runtime_error("Invalid weather forecast.");
        }
        const auto existing = forecasts_.find(forecast.fieldId);
        if (existing != forecasts_.end() && forecast.issuedAt < existing->second.issuedAt) {
            throw std::runtime_error("Cannot replace a forecast with an older issue time.");
        }
        forecasts_[forecast.fieldId] = forecast;
    }

    IrrigationTask makeTask(const Field& field) const {
        const auto reading = moisture_.find(field.id);
        const auto forecast = forecasts_.find(field.id);
        if (reading == moisture_.end() || forecast == forecasts_.end()) {
            throw std::runtime_error("Both moisture and weather data are required for field " + std::to_string(field.id));
        }
        const CropProfile& crop = crops_.at(field.cropName);
        const SoilProfile& soil = soils_.at(field.soilType);
        const double deficit = std::max(0.0, crop.idealMoisturePercent - reading->second.moisturePercent);
        const MoistureStatus status = reading->second.moisturePercent >= crop.idealMoisturePercent ? MoistureStatus::Safe
                                    : reading->second.moisturePercent < crop.minimumMoisturePercent ? MoistureStatus::Critical
                                                                                                     : MoistureStatus::NeedsWater;
        const double gross = deficit * field.areaHectares * kLitresPerHectarePerMoisturePercent * soil.irrigationMultiplier;
        const double forecastRain = forecast->second.expectedRainfallMm * field.areaHectares * kLitresPerHectarePerRainfallMm *
                                    kEffectiveRainfallFactor;
        const double rainCredit = status == MoistureStatus::Critical ? 0.0 : std::min(gross, forecastRain);
        const double recommended = status == MoistureStatus::Safe ? 0.0 : std::max(0.0, gross - rainCredit);
        double score = deficit * crop.priorityWeight * 10.0;
        std::string reason = "Moisture deficit and crop importance";
        if (status == MoistureStatus::Critical) {
            score += kCriticalBoost;
            reason = "Critical moisture boost + crop importance";
        }
        const double heatBoost = std::max(0.0, forecast->second.maximumTemperatureC - kTemperatureBaselineC) *
                                 kTemperatureScorePerDegree;
        score += heatBoost;
        if (heatBoost > 0) reason += " + heat stress";
        if (status != MoistureStatus::Critical && forecast->second.forecastWindowHours <= 24) {
            const double penalty = std::min(kMaximumRainPenalty, forecast->second.expectedRainfallMm * kRainPenaltyPerMm);
            score -= penalty;
            if (penalty > 0) reason += " - near-term rain";
        }
        const std::string statusText = status == MoistureStatus::Safe ? "Safe"
                                     : status == MoistureStatus::NeedsWater ? "Needs Water"
                                                                            : "Critical";
        return {field.id, recommended, std::max(0.0, score), statusText, reason};
    }

    static int selectSource(const IrrigationTask& task, const std::vector<SourceRuntime>& sources) {
        int selected = -1;
        double selectedStart = 0;
        double selectedRemaining = 0;
        for (std::size_t index = 0; index < sources.size(); ++index) {
            const SourceRuntime& runtime = sources[index];
            if (!runtime.source.powerAvailable || runtime.remainingWaterLitres < task.recommendedWaterLitres) continue;
            const double start = std::max(runtime.nextAvailableHour, static_cast<double>(runtime.source.availableStartHour));
            const double duration = task.recommendedWaterLitres / runtime.source.pumpCapacityLitresPerHour;
            if (start + duration > runtime.source.availableEndHour) continue;
            const double remaining = runtime.remainingWaterLitres - task.recommendedWaterLitres;
            if (selected < 0 || start < selectedStart || (start == selectedStart && remaining < selectedRemaining) ||
                (start == selectedStart && remaining == selectedRemaining && runtime.source.id < sources[static_cast<std::size_t>(selected)].source.id)) {
                selected = static_cast<int>(index);
                selectedStart = start;
                selectedRemaining = remaining;
            }
        }
        return selected;
    }

    std::unordered_map<int, Field> fields_;
    std::unordered_map<std::string, CropProfile> crops_;
    std::unordered_map<std::string, SoilProfile> soils_;
    std::vector<WaterSource> sources_;
    std::unordered_map<int, SoilMoistureReading> moisture_;
    std::unordered_map<int, WeatherForecast> forecasts_;
};

std::string hourLabel(double hour) {
    const int wholeHour = static_cast<int>(hour);
    const int minutes = static_cast<int>((hour - wholeHour) * 60 + 0.5);
    std::ostringstream output;
    output << std::setfill('0') << std::setw(2) << wholeHour << ':' << std::setw(2) << minutes;
    return output.str();
}

void printSources(const ResourcePlan& plan) {
    std::cout << "\nWATER SOURCE STATUS\n" << std::string(110, '-') << '\n';
    std::cout << std::left << std::setw(8) << "ID" << std::setw(28) << "Source" << std::setw(12) << "Type"
              << std::setw(15) << "Start water" << std::setw(16) << "Remaining water" << std::setw(14) << "Pump L/h"
              << "Power window\n";
    for (const SourceRuntime& runtime : plan.sourceStates) {
        const WaterSource& source = runtime.source;
        std::cout << std::left << std::setw(8) << source.id << std::setw(28) << source.name << std::setw(12) << source.type
                  << std::setw(15) << std::fixed << std::setprecision(0) << source.availableWaterLitres << std::setw(16)
                  << runtime.remainingWaterLitres << std::setw(14) << source.pumpCapacityLitresPerHour
                  << (source.powerAvailable ? hourLabel(source.availableStartHour) + "-" + hourLabel(source.availableEndHour) : "Unavailable") << '\n';
    }
}

void printAllocations(const ResourceManager& manager, const ResourcePlan& plan) {
    std::cout << "\nRESOURCE-AWARE IRRIGATION PLAN\n" << std::string(112, '-') << '\n';
    std::cout << std::left << std::setw(8) << "Field" << std::setw(24) << "Field name" << std::setw(10) << "Source"
              << std::setw(16) << "Water (L)" << std::setw(14) << "Start" << "Finish\n";
    for (const IrrigationAllocation& allocation : plan.allocations) {
        const Field* field = manager.findField(allocation.fieldId);
        std::cout << std::left << std::setw(8) << allocation.fieldId << std::setw(24) << field->name << std::setw(10)
                  << allocation.sourceId << std::setw(16) << std::fixed << std::setprecision(0) << allocation.allocatedWaterLitres
                  << std::setw(14) << hourLabel(allocation.startHour) << hourLabel(allocation.endHour) << '\n';
    }
    if (plan.allocations.empty()) std::cout << "No irrigation tasks could be allocated.\n";
}

void printUnallocated(const ResourceManager& manager, const ResourcePlan& plan) {
    std::cout << "\nUNALLOCATED TASKS\n" << std::string(72, '-') << '\n';
    if (plan.unallocatedTasks.empty()) {
        std::cout << "All scheduled irrigation tasks have a feasible source and power window.\n";
        return;
    }
    for (const IrrigationTask& task : plan.unallocatedTasks) {
        const Field* field = manager.findField(task.fieldId);
        std::cout << "Field " << task.fieldId << " (" << field->name << "): " << std::fixed << std::setprecision(0)
                  << task.recommendedWaterLitres << " L could not be allocated.\n";
    }
}

void printMenu() {
    std::cout << "\n1. View source status\n2. View resource-aware irrigation plan\n3. View unallocated tasks\n"
              << "0. Exit\nChoose an option: ";
}

} // namespace

int main() {
    try {
        const auto crops = loadCrops("data/crop_profiles.csv");
        const auto soils = loadSoils("data/soil_profiles.csv");
        const auto fields = loadFields("data/fields.csv", crops, soils);
        const auto sources = loadWaterSources("data/water_sources.csv");
        ResourceManager manager(fields, crops, soils, sources);
        manager.loadMoisture("data/soil_moisture_readings.csv");
        manager.loadForecasts("data/weather_forecasts.csv");

        std::cout << "Smart Crop-Based Irrigation System - Phase 7\n"
                  << "Tasks are allocated only when source volume, pump capacity, and power windows permit it.\n";
        while (true) {
            printMenu();
            std::string choice;
            if (!std::getline(std::cin, choice) || choice == "0") break;
            try {
                const ResourcePlan plan = manager.buildPlan();
                if (choice == "1") printSources(plan);
                else if (choice == "2") printAllocations(manager, plan);
                else if (choice == "3") printUnallocated(manager, plan);
                else std::cout << "Choose a valid menu option.\n";
            } catch (const std::exception& error) {
                std::cout << "Could not complete request: " << error.what() << '\n';
            }
        }
        std::cout << "Phase 7 session ended.\n";
    } catch (const std::exception& error) {
        std::cerr << "Startup error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
