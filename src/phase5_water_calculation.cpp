#include "irrigation_models.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

// Prototype calibration constants. They can be replaced by crop-stage/root-zone calibration data later.
constexpr double kLitresPerHectarePerMoisturePercent = 10000.0;
constexpr double kLitresPerHectarePerRainfallMm = 10000.0;
constexpr double kEffectiveRainfallFactor = 0.75;

enum class MoistureStatus { Safe, NeedsWater, Critical };

struct CalculationResult {
    WaterRequirement water;
    MoistureStatus moistureStatus;
    std::string recommendation;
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

class WaterCalculator {
public:
    WaterCalculator(std::unordered_map<int, Field> fields, std::unordered_map<std::string, CropProfile> crops,
                    std::unordered_map<std::string, SoilProfile> soils)
        : fields_(std::move(fields)), crops_(std::move(crops)), soils_(std::move(soils)) {}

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

    const Field* findField(int fieldId) const {
        const auto found = fields_.find(fieldId);
        return found == fields_.end() ? nullptr : &found->second;
    }

    CalculationResult calculate(const Field& field) const {
        const auto moisture = moisture_.find(field.id);
        const auto forecast = forecasts_.find(field.id);
        if (moisture == moisture_.end() || forecast == forecasts_.end()) {
            throw std::runtime_error("Both moisture and weather data are required.");
        }
        const CropProfile& crop = crops_.at(field.cropName);
        const SoilProfile& soil = soils_.at(field.soilType);
        const double deficit = std::max(0.0, crop.idealMoisturePercent - moisture->second.moisturePercent);
        const MoistureStatus status = moisture->second.moisturePercent >= crop.idealMoisturePercent ? MoistureStatus::Safe
                                    : moisture->second.moisturePercent < crop.minimumMoisturePercent ? MoistureStatus::Critical
                                                                                                      : MoistureStatus::NeedsWater;
        const double gross = deficit * field.areaHectares * kLitresPerHectarePerMoisturePercent * soil.irrigationMultiplier;
        const double forecastRain = forecast->second.expectedRainfallMm * field.areaHectares * kLitresPerHectarePerRainfallMm *
                                    kEffectiveRainfallFactor;
        const double credit = status == MoistureStatus::Critical ? 0.0 : std::min(gross, forecastRain);
        const double recommended = status == MoistureStatus::Safe ? 0.0 : std::max(0.0, gross - credit);

        WaterRequirement requirement{field.id, deficit, gross, forecastRain, credit, recommended};
        if (status == MoistureStatus::Safe) {
            return {requirement, status, "No irrigation needed; moisture is at or above the ideal level."};
        }
        if (status == MoistureStatus::Critical) {
            return {requirement, status, "Irrigate now; forecast rain is not credited against a critical moisture deficit."};
        }
        if (recommended == 0) {
            return {requirement, status, "Postpone irrigation; the effective forecast rainfall covers the calculated requirement."};
        }
        return {requirement, status, "Schedule the calculated irrigation volume after accounting for effective forecast rainfall."};
    }

    std::vector<const Field*> fields() const {
        std::vector<const Field*> result;
        for (const auto& [id, field] : fields_) result.push_back(&field);
        std::sort(result.begin(), result.end(), [](const Field* left, const Field* right) { return left->id < right->id; });
        return result;
    }

private:
    void validateField(int fieldId) const {
        if (fields_.find(fieldId) == fields_.end()) throw std::runtime_error("Unknown field ID " + std::to_string(fieldId));
    }

    std::unordered_map<int, Field> fields_;
    std::unordered_map<std::string, CropProfile> crops_;
    std::unordered_map<std::string, SoilProfile> soils_;
    std::unordered_map<int, SoilMoistureReading> moisture_;
    std::unordered_map<int, WeatherForecast> forecasts_;
};

std::string statusLabel(MoistureStatus status) {
    if (status == MoistureStatus::Safe) return "Safe";
    if (status == MoistureStatus::NeedsWater) return "Needs Water";
    return "Critical";
}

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

void printCalculation(const WaterCalculator& calculator, const Field& field) {
    const CalculationResult result = calculator.calculate(field);
    const WaterRequirement& water = result.water;
    std::cout << "\nField " << field.id << " - " << field.name << "\n"
              << "Crop: " << field.cropName << " | Soil: " << field.soilType << " | Area: " << field.areaHectares << " ha\n"
              << "Moisture status: " << statusLabel(result.moistureStatus) << " | Deficit to ideal: " << water.moistureDeficitPercent << "%\n"
              << "Gross water requirement: " << std::fixed << std::setprecision(0) << water.grossWaterLitres << " L\n"
              << "Forecast rainfall volume (75% effective): " << water.forecastRainfallLitres << " L\n"
              << "Rainfall credit applied: " << water.rainfallCreditLitres << " L\n"
              << "Recommended irrigation: " << water.recommendedWaterLitres << " L\n"
              << "Decision: " << result.recommendation << "\n";
}

void printSummary(const WaterCalculator& calculator, bool onlyWaterRequired) {
    std::cout << "\nWATER REQUIREMENT SUMMARY\n" << std::string(112, '-') << '\n';
    std::cout << std::left << std::setw(8) << "Field" << std::setw(20) << "Crop" << std::setw(15) << "Status"
              << std::setw(16) << "Gross (L)" << std::setw(18) << "Rain credit (L)" << "Recommended (L)\n";
    double total = 0;
    std::size_t shown = 0;
    for (const Field* field : calculator.fields()) {
        const CalculationResult result = calculator.calculate(*field);
        if (onlyWaterRequired && result.water.recommendedWaterLitres <= 0) continue;
        ++shown;
        total += result.water.recommendedWaterLitres;
        std::cout << std::left << std::setw(8) << field->id << std::setw(20) << field->cropName
                  << std::setw(15) << statusLabel(result.moistureStatus) << std::setw(16) << std::fixed
                  << std::setprecision(0) << result.water.grossWaterLitres << std::setw(18)
                  << result.water.rainfallCreditLitres << result.water.recommendedWaterLitres << '\n';
    }
    if (shown == 0) std::cout << "No fields match this view.\n";
    else std::cout << "\nTotal recommended water: " << total << " L\n";
}

void printMenu() {
    std::cout << "\n1. View all water calculations\n2. View one field calculation\n3. View fields requiring water\n"
              << "0. Exit\nChoose an option: ";
}

} // namespace

int main() {
    try {
        const auto crops = loadCrops("data/crop_profiles.csv");
        const auto soils = loadSoils("data/soil_profiles.csv");
        const auto fields = loadFields("data/fields.csv", crops, soils);
        WaterCalculator calculator(fields, crops, soils);
        calculator.loadMoisture("data/soil_moisture_readings.csv");
        calculator.loadForecasts("data/weather_forecasts.csv");

        std::cout << "Smart Crop-Based Irrigation System - Phase 5\n"
                  << "Water volumes use soil adjustment and effective forecast rainfall.\n";
        while (true) {
            printMenu();
            std::string choice;
            if (!std::getline(std::cin, choice) || choice == "0") break;
            try {
                if (choice == "1") printSummary(calculator, false);
                else if (choice == "2") {
                    const Field* field = calculator.findField(readPositiveInt("Field ID: "));
                    if (field) printCalculation(calculator, *field);
                    else std::cout << "Field not found.\n";
                } else if (choice == "3") printSummary(calculator, true);
                else std::cout << "Choose a valid menu option.\n";
            } catch (const std::exception& error) {
                std::cout << "Could not complete request: " << error.what() << '\n';
            }
        }
        std::cout << "Phase 5 session ended.\n";
    } catch (const std::exception& error) {
        std::cerr << "Startup error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
