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

constexpr double kLitresPerHectarePerMoisturePercent = 10000.0;
constexpr double kLitresPerHectarePerRainfallMm = 10000.0;
constexpr double kEffectiveRainfallFactor = 0.75;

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
                         toDouble(cells[3], "ideal moisture", lineNumber), toDouble(cells[4], "priority", lineNumber),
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
        SoilProfile soil{cells[0], toDouble(cells[1], "retention", lineNumber), toDouble(cells[2], "multiplier", lineNumber), cells[3]};
        if (soil.name.empty() || soil.waterRetentionFactor <= 0 || soil.waterRetentionFactor > 1 || soil.irrigationMultiplier <= 0 ||
            !soils.emplace(soil.name, soil).second) throw std::runtime_error("Invalid or duplicate soil profile on line " + std::to_string(lineNumber));
    }
    return soils;
}

std::unordered_map<int, Field> loadFields(const std::string& path, const std::unordered_map<std::string, CropProfile>& crops,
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
        Field field{toInt(cells[0], "field ID", lineNumber), toInt(cells[1], "farmer ID", lineNumber), cells[2], cells[3], cells[4],
                    toDouble(cells[5], "area", lineNumber), cells[6], cells[7]};
        if (field.id <= 0 || field.areaHectares <= 0 || crops.find(field.cropName) == crops.end() || soils.find(field.soilType) == soils.end() ||
            !fields.emplace(field.id, field).second) throw std::runtime_error("Invalid or duplicate field on line " + std::to_string(lineNumber));
    }
    return fields;
}

std::unordered_map<std::string, IrrigationMethodProfile> loadMethods(const std::string& path,
                                                                       const std::unordered_map<std::string, CropProfile>& crops) {
    auto input = openCsv(path);
    std::unordered_map<std::string, IrrigationMethodProfile> methods;
    std::string line;
    int lineNumber = 1;
    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        const auto cells = splitCsvLine(line);
        if (cells.size() != 5) throw std::runtime_error("Expected 5 columns in " + path + " on line " + std::to_string(lineNumber));
        IrrigationMethodProfile method{cells[0], cells[1], toDouble(cells[2], "efficiency", lineNumber),
                                       toDouble(cells[3], "application rate", lineNumber), cells[4]};
        const auto crop = crops.find(method.cropName);
        if (crop == crops.end() || method.method != crop->second.irrigationMethod || method.applicationEfficiencyPercent <= 0 ||
            method.applicationEfficiencyPercent > 100 || method.applicationRateLitresPerHour <= 0 || method.indiaRationale.empty() ||
            !methods.emplace(method.cropName, method).second) {
            throw std::runtime_error("Invalid method profile on line " + std::to_string(lineNumber));
        }
    }
    return methods;
}

class MethodPlanner {
public:
    MethodPlanner(std::unordered_map<int, Field> fields, std::unordered_map<std::string, CropProfile> crops,
                  std::unordered_map<std::string, SoilProfile> soils, std::unordered_map<std::string, IrrigationMethodProfile> methods)
        : fields_(std::move(fields)), crops_(std::move(crops)), soils_(std::move(soils)), methods_(std::move(methods)) {}

    void loadMoisture(const std::string& path) { loadTimedData(path, 3, true); }
    void loadForecasts(const std::string& path) { loadTimedData(path, 7, false); }

    const Field* findField(int fieldId) const {
        const auto found = fields_.find(fieldId);
        return found == fields_.end() ? nullptr : &found->second;
    }

    WaterRequirement waterFor(const Field& field) const {
        const auto reading = moisture_.find(field.id);
        const auto forecast = forecasts_.find(field.id);
        if (reading == moisture_.end() || forecast == forecasts_.end()) throw std::runtime_error("Missing field input data.");
        const CropProfile& crop = crops_.at(field.cropName);
        const SoilProfile& soil = soils_.at(field.soilType);
        const double deficit = std::max(0.0, crop.idealMoisturePercent - reading->second.moisturePercent);
        const double gross = deficit * field.areaHectares * kLitresPerHectarePerMoisturePercent * soil.irrigationMultiplier;
        const bool critical = reading->second.moisturePercent < crop.minimumMoisturePercent;
        const bool safe = reading->second.moisturePercent >= crop.idealMoisturePercent;
        const double rain = forecast->second.expectedRainfallMm * field.areaHectares * kLitresPerHectarePerRainfallMm * kEffectiveRainfallFactor;
        const double credit = critical ? 0.0 : std::min(gross, rain);
        return {field.id, deficit, gross, rain, credit, safe ? 0.0 : std::max(0.0, gross - credit)};
    }

    const IrrigationMethodProfile& methodFor(const Field& field) const { return methods_.at(field.cropName); }
    const SoilProfile& soilFor(const Field& field) const { return soils_.at(field.soilType); }

    std::vector<const Field*> fields() const {
        std::vector<const Field*> result;
        for (const auto& [id, field] : fields_) result.push_back(&field);
        std::sort(result.begin(), result.end(), [](const Field* left, const Field* right) { return left->id < right->id; });
        return result;
    }

private:
    void loadTimedData(const std::string& path, int expectedColumns, bool isMoisture) {
        auto input = openCsv(path);
        std::string line;
        int lineNumber = 1;
        while (std::getline(input, line)) {
            ++lineNumber;
            if (trim(line).empty()) continue;
            const auto cells = splitCsvLine(line);
            const int columnCount = static_cast<int>(cells.size());
            // Forecast rows may carry an optional trailing "source" column written by the web app.
            if (columnCount != expectedColumns && !(!isMoisture && columnCount == expectedColumns + 1)) throw std::runtime_error("Unexpected columns in " + path);
            const int fieldId = toInt(cells[0], "field ID", lineNumber);
            if (!findField(fieldId)) throw std::runtime_error("Unknown field ID on line " + std::to_string(lineNumber));
            if (isMoisture) {
                const double moisture = toDouble(cells[2], "moisture", lineNumber);
                if (cells[1].empty() || moisture < 0 || moisture > 100) throw std::runtime_error("Invalid moisture data on line " + std::to_string(lineNumber));
                if (!moisture_.count(fieldId) || cells[1] >= moisture_[fieldId].recordedAt) moisture_[fieldId] = {fieldId, cells[1], moisture};
            } else {
                WeatherForecast forecast{fieldId, cells[1], toInt(cells[2], "window", lineNumber), toDouble(cells[3], "rain", lineNumber),
                                         toDouble(cells[4], "temperature", lineNumber), toDouble(cells[5], "humidity", lineNumber), cells[6]};
                if (forecast.issuedAt.empty() || forecast.forecastWindowHours <= 0 || forecast.expectedRainfallMm < 0 ||
                    forecast.maximumTemperatureC < 0 || forecast.maximumTemperatureC > 60 || forecast.humidityPercent < 0 ||
                    forecast.humidityPercent > 100 || forecast.monsoonCondition.empty()) throw std::runtime_error("Invalid forecast data on line " + std::to_string(lineNumber));
                if (!forecasts_.count(fieldId) || forecast.issuedAt >= forecasts_[fieldId].issuedAt) forecasts_[fieldId] = forecast;
            }
        }
    }

    std::unordered_map<int, Field> fields_;
    std::unordered_map<std::string, CropProfile> crops_;
    std::unordered_map<std::string, SoilProfile> soils_;
    std::unordered_map<std::string, IrrigationMethodProfile> methods_;
    std::unordered_map<int, SoilMoistureReading> moisture_;
    std::unordered_map<int, WeatherForecast> forecasts_;
};

std::string operationalGuidance(const Field& field, const IrrigationMethodProfile& method) {
    if (field.soilType == "Sandy soil") return "Use shorter, split cycles to reduce deep drainage loss.";
    if (field.soilType == "Black soil") return "Use controlled cycles to avoid waterlogging in high-retention soil.";
    if (method.method == "Controlled flooding") return "Maintain level bunds and avoid unnecessary standing water.";
    if (method.method == "Drip") return "Inspect emitters and keep application concentrated near the root zone.";
    return "Apply uniformly and check for runoff before extending the cycle.";
}

int readPositiveInt(const std::string& label) {
    while (true) {
        std::cout << label;
        std::string input;
        std::getline(std::cin, input);
        try { const int value = toInt(trim(input), "input", 0); if (value > 0) return value; } catch (const std::exception&) {}
        std::cout << "Enter a positive whole number.\n";
    }
}

void printRecommendation(const MethodPlanner& planner, const Field& field) {
    const WaterRequirement water = planner.waterFor(field);
    const IrrigationMethodProfile& method = planner.methodFor(field);
    const double hours = water.recommendedWaterLitres / method.applicationRateLitresPerHour;
    std::cout << "\nField " << field.id << " - " << field.name << "\n"
              << "Crop: " << field.cropName << " | Soil: " << field.soilType << "\n"
              << "Recommended method: " << method.method << " (estimated efficiency " << method.applicationEfficiencyPercent << "%)\n"
              << "Water requirement: " << std::fixed << std::setprecision(0) << water.recommendedWaterLitres << " L\n";
    if (water.recommendedWaterLitres > 0) std::cout << "Estimated application time: " << std::setprecision(2) << hours << " hours at " << std::setprecision(0) << method.applicationRateLitresPerHour << " L/h\n";
    else std::cout << "No irrigation is needed now; use this method at the next scheduled cycle.\n";
    std::cout << "India-specific rationale: " << method.indiaRationale << "\n"
              << "Field guidance: " << operationalGuidance(field, method) << "\n";
}

void printPlan(const MethodPlanner& planner, bool waterOnly) {
    std::cout << "\nCROP-WISE IRRIGATION METHOD PLAN\n" << std::string(106, '-') << '\n';
    std::cout << std::left << std::setw(8) << "Field" << std::setw(14) << "Crop" << std::setw(22) << "Method"
              << std::setw(14) << "Water (L)" << std::setw(15) << "Run time (h)" << "Efficiency\n";
    for (const Field* field : planner.fields()) {
        const WaterRequirement water = planner.waterFor(*field);
        if (waterOnly && water.recommendedWaterLitres <= 0) continue;
        const IrrigationMethodProfile& method = planner.methodFor(*field);
        const double hours = water.recommendedWaterLitres / method.applicationRateLitresPerHour;
        std::cout << std::left << std::setw(8) << field->id << std::setw(14) << field->cropName << std::setw(22) << method.method
                  << std::setw(14) << std::fixed << std::setprecision(0) << water.recommendedWaterLitres << std::setw(15)
                  << std::setprecision(2) << hours << method.applicationEfficiencyPercent << "%\n";
    }
}

void printMenu() {
    std::cout << "\n1. View all method recommendations\n2. View methods for fields requiring water\n3. View one field recommendation\n"
              << "0. Exit\nChoose an option: ";
}

} // namespace

int main() {
    try {
        const auto crops = loadCrops("data/crop_profiles.csv");
        const auto soils = loadSoils("data/soil_profiles.csv");
        const auto fields = loadFields("data/fields.csv", crops, soils);
        const auto methods = loadMethods("data/irrigation_method_profiles.csv", crops);
        MethodPlanner planner(fields, crops, soils, methods);
        planner.loadMoisture("data/soil_moisture_readings.csv");
        planner.loadForecasts("data/weather_forecasts.csv");
        std::cout << "Smart Crop-Based Irrigation System - Phase 8\n";
        while (true) {
            printMenu();
            std::string choice;
            if (!std::getline(std::cin, choice) || choice == "0") break;
            try {
                if (choice == "1") printPlan(planner, false);
                else if (choice == "2") printPlan(planner, true);
                else if (choice == "3") { const Field* field = planner.findField(readPositiveInt("Field ID: ")); if (field) printRecommendation(planner, *field); else std::cout << "Field not found.\n"; }
                else std::cout << "Choose a valid menu option.\n";
            } catch (const std::exception& error) { std::cout << "Could not complete request: " << error.what() << '\n'; }
        }
        std::cout << "Phase 8 session ended.\n";
    } catch (const std::exception& error) {
        std::cerr << "Startup error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
