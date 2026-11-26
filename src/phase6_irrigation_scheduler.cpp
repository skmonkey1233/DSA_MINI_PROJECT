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

class IrrigationScheduler {
public:
    IrrigationScheduler(std::unordered_map<int, Field> fields, std::unordered_map<std::string, CropProfile> crops,
                        std::unordered_map<std::string, SoilProfile> soils)
        : fields_(std::move(fields)), crops_(std::move(crops)), soils_(std::move(soils)) {}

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

    std::vector<IrrigationTask> buildSchedule() const {
        std::priority_queue<IrrigationTask, std::vector<IrrigationTask>, HigherPriority> pending;
        for (const auto& [id, field] : fields_) {
            const IrrigationTask task = makeTask(field);
            if (task.recommendedWaterLitres > 0) pending.push(task);
        }

        std::vector<IrrigationTask> schedule;
        while (!pending.empty()) {
            schedule.push_back(pending.top());
            pending.pop();
        }
        return schedule;
    }

    std::queue<IrrigationTask> buildDispatchQueue() const {
        std::queue<IrrigationTask> dispatch;
        for (const IrrigationTask& task : buildSchedule()) dispatch.push(task);
        return dispatch;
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
        const double grossWater = deficit * field.areaHectares * kLitresPerHectarePerMoisturePercent * soil.irrigationMultiplier;
        const double forecastRain = forecast->second.expectedRainfallMm * field.areaHectares * kLitresPerHectarePerRainfallMm *
                                    kEffectiveRainfallFactor;
        const double rainCredit = status == MoistureStatus::Critical ? 0.0 : std::min(grossWater, forecastRain);
        const double recommendedWater = status == MoistureStatus::Safe ? 0.0 : std::max(0.0, grossWater - rainCredit);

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
            const double rainPenalty = std::min(kMaximumRainPenalty, forecast->second.expectedRainfallMm * kRainPenaltyPerMm);
            score -= rainPenalty;
            if (rainPenalty > 0) reason += " - near-term rain";
        }

        const std::string statusText = status == MoistureStatus::Safe ? "Safe"
                                     : status == MoistureStatus::NeedsWater ? "Needs Water"
                                                                            : "Critical";
        return {field.id, recommendedWater, std::max(0.0, score), statusText, reason};
    }

    std::unordered_map<int, Field> fields_;
    std::unordered_map<std::string, CropProfile> crops_;
    std::unordered_map<std::string, SoilProfile> soils_;
    std::unordered_map<int, SoilMoistureReading> moisture_;
    std::unordered_map<int, WeatherForecast> forecasts_;
};

int readPositiveInt(const std::string& label) {
    while (true) {
        std::cout << label;
        std::string input;
        std::getline(std::cin, input);
        try {
            const int value = toInt(trim(input), "input", 0);
            if (value > 0) return value;
        } catch (const std::exception&) {
        }
        std::cout << "Enter a positive whole number.\n";
    }
}

void printSchedule(const IrrigationScheduler& scheduler) {
    const std::vector<IrrigationTask> schedule = scheduler.buildSchedule();
    std::cout << "\nDAILY PRIORITY IRRIGATION SCHEDULE\n" << std::string(116, '-') << '\n';
    std::cout << std::left << std::setw(6) << "Rank" << std::setw(8) << "Field" << std::setw(24) << "Field name"
              << std::setw(12) << "Crop" << std::setw(14) << "Water (L)" << std::setw(12) << "Score" << "Reason\n";
    for (std::size_t index = 0; index < schedule.size(); ++index) {
        const IrrigationTask& task = schedule[index];
        const Field* field = scheduler.findField(task.fieldId);
        std::cout << std::left << std::setw(6) << index + 1 << std::setw(8) << task.fieldId << std::setw(24) << field->name
                  << std::setw(12) << field->cropName << std::setw(14) << std::fixed << std::setprecision(0)
                  << task.recommendedWaterLitres << std::setw(12) << std::setprecision(1) << task.priorityScore
                  << task.priorityReason << '\n';
    }
    if (schedule.empty()) std::cout << "No irrigation is required from the current data.\n";
}

void printDispatchQueue(const IrrigationScheduler& scheduler) {
    std::queue<IrrigationTask> dispatch = scheduler.buildDispatchQueue();
    std::cout << "\nPUMP DISPATCH QUEUE (FIFO after priority scheduling)\n" << std::string(76, '-') << '\n';
    std::size_t position = 1;
    while (!dispatch.empty()) {
        const IrrigationTask task = dispatch.front();
        dispatch.pop();
        const Field* field = scheduler.findField(task.fieldId);
        std::cout << position++ << ". Field " << task.fieldId << " (" << field->name << "): "
                  << std::fixed << std::setprecision(0) << task.recommendedWaterLitres << " L\n";
    }
    if (position == 1) std::cout << "Queue is empty.\n";
}

void printFieldTask(const IrrigationScheduler& scheduler, int fieldId) {
    const Field* requestedField = scheduler.findField(fieldId);
    if (!requestedField) {
        std::cout << "Field not found.\n";
        return;
    }
    for (const IrrigationTask& task : scheduler.buildSchedule()) {
        if (task.fieldId == fieldId) {
            std::cout << "\nField " << fieldId << " task\nWater: " << std::fixed << std::setprecision(0)
                      << task.recommendedWaterLitres << " L\nPriority score: " << std::setprecision(1)
                      << task.priorityScore << "\nStatus: " << task.moistureStatus << "\nReason: " << task.priorityReason << '\n';
            return;
        }
    }
    std::cout << "Field " << fieldId << " is not scheduled because its calculated water requirement is zero.\n";
}

void printMenu() {
    std::cout << "\n1. View priority schedule\n2. View pump dispatch queue\n3. View one field task\n"
              << "0. Exit\nChoose an option: ";
}

} // namespace

int main() {
    try {
        const auto crops = loadCrops("data/crop_profiles.csv");
        const auto soils = loadSoils("data/soil_profiles.csv");
        const auto fields = loadFields("data/fields.csv", crops, soils);
        IrrigationScheduler scheduler(fields, crops, soils);
        scheduler.loadMoisture("data/soil_moisture_readings.csv");
        scheduler.loadForecasts("data/weather_forecasts.csv");

        std::cout << "Smart Crop-Based Irrigation System - Phase 6\n"
                  << "A max-priority queue ranks irrigation tasks before the pump dispatch queue is built.\n";
        while (true) {
            printMenu();
            std::string choice;
            if (!std::getline(std::cin, choice) || choice == "0") break;
            try {
                if (choice == "1") printSchedule(scheduler);
                else if (choice == "2") printDispatchQueue(scheduler);
                else if (choice == "3") printFieldTask(scheduler, readPositiveInt("Field ID: "));
                else std::cout << "Choose a valid menu option.\n";
            } catch (const std::exception& error) {
                std::cout << "Could not complete request: " << error.what() << '\n';
            }
        }
        std::cout << "Phase 6 session ended.\n";
    } catch (const std::exception& error) {
        std::cerr << "Startup error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
