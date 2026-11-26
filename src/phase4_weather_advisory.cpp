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

constexpr double kSufficientRainfallMm = 10.0;
constexpr int kRainSoonHours = 24;
constexpr double kHeatAlertTemperatureC = 38.0;
constexpr double kLowRainfallMm = 5.0;

enum class MoistureStatus { Safe, NeedsWater, Critical };
enum class IrrigationAdvice { MonitorOnly, PostponeForRain, ScheduleIrrigation, IrrigateSoonHeatAlert, IrrigateImmediately };

struct Advisory {
    MoistureStatus moistureStatus;
    IrrigationAdvice irrigationAdvice;
    double moistureDeficit{};
    std::string reason;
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

std::unordered_map<int, Field> loadFields(const std::string& path,
                                          const std::unordered_map<std::string, CropProfile>& crops) {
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
            !fields.emplace(field.id, field).second) {
            throw std::runtime_error("Invalid or duplicate field on line " + std::to_string(lineNumber));
        }
    }
    return fields;
}

class WeatherAdvisor {
public:
    WeatherAdvisor(std::unordered_map<int, Field> fields, std::unordered_map<std::string, CropProfile> crops)
        : fields_(std::move(fields)), crops_(std::move(crops)) {}

    void recordMoisture(const SoilMoistureReading& reading) {
        validateField(reading.fieldId);
        if (reading.recordedAt.empty() || reading.moisturePercent < 0 || reading.moisturePercent > 100) {
            throw std::runtime_error("A moisture reading needs a timestamp and a value between 0 and 100 percent.");
        }
        const auto current = moisture_.find(reading.fieldId);
        if (current != moisture_.end() && reading.recordedAt < current->second.recordedAt) {
            throw std::runtime_error("Cannot replace a moisture reading with an older timestamp.");
        }
        moisture_[reading.fieldId] = reading;
    }

    void recordForecast(const WeatherForecast& forecast) {
        validateField(forecast.fieldId);
        if (forecast.issuedAt.empty() || forecast.forecastWindowHours <= 0 || forecast.forecastWindowHours > 168 ||
            forecast.expectedRainfallMm < 0 || forecast.maximumTemperatureC < 0 || forecast.maximumTemperatureC > 60 ||
            forecast.humidityPercent < 0 || forecast.humidityPercent > 100 || forecast.monsoonCondition.empty()) {
            throw std::runtime_error("Forecast values are outside the supported range.");
        }
        const auto current = forecasts_.find(forecast.fieldId);
        if (current != forecasts_.end() && forecast.issuedAt < current->second.issuedAt) {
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

    const SoilMoistureReading* moistureFor(int fieldId) const {
        const auto found = moisture_.find(fieldId);
        return found == moisture_.end() ? nullptr : &found->second;
    }

    const WeatherForecast* forecastFor(int fieldId) const {
        const auto found = forecasts_.find(fieldId);
        return found == forecasts_.end() ? nullptr : &found->second;
    }

    Advisory advise(const Field& field) const {
        const SoilMoistureReading* reading = moistureFor(field.id);
        const WeatherForecast* forecast = forecastFor(field.id);
        if (!reading || !forecast) throw std::runtime_error("A moisture reading and weather forecast are both required.");

        const CropProfile& crop = crops_.at(field.cropName);
        const double deficit = std::max(0.0, crop.idealMoisturePercent - reading->moisturePercent);
        const MoistureStatus status = reading->moisturePercent >= crop.idealMoisturePercent ? MoistureStatus::Safe
                                    : reading->moisturePercent < crop.minimumMoisturePercent ? MoistureStatus::Critical
                                                                                              : MoistureStatus::NeedsWater;
        const bool rainSoon = forecast->forecastWindowHours <= kRainSoonHours &&
                              forecast->expectedRainfallMm >= kSufficientRainfallMm;
        const bool hotAndDry = forecast->maximumTemperatureC >= kHeatAlertTemperatureC &&
                               forecast->expectedRainfallMm < kLowRainfallMm;

        if (status == MoistureStatus::Critical) {
            return {status, IrrigationAdvice::IrrigateImmediately, deficit,
                    "Moisture is below the crop minimum; forecast rain is not used to delay this critical irrigation."};
        }
        if (status == MoistureStatus::Safe) {
            return {status, IrrigationAdvice::MonitorOnly, 0, "Moisture is already at or above the crop's ideal level."};
        }
        if (rainSoon) {
            return {status, IrrigationAdvice::PostponeForRain, deficit,
                    "At least 10 mm rain is expected within 24 hours; postpone irrigation and recheck moisture afterward."};
        }
        if (hotAndDry) {
            return {status, IrrigationAdvice::IrrigateSoonHeatAlert, deficit,
                    "High temperature with little rain forecast may increase moisture loss."};
        }
        return {status, IrrigationAdvice::ScheduleIrrigation, deficit,
                "Moisture is below ideal and no sufficient near-term rainfall is forecast."};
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
    std::unordered_map<int, SoilMoistureReading> moisture_;
    std::unordered_map<int, WeatherForecast> forecasts_;
};

std::string moistureLabel(MoistureStatus status) {
    if (status == MoistureStatus::Safe) return "Safe";
    if (status == MoistureStatus::NeedsWater) return "Needs Water";
    return "Critical";
}

std::string adviceLabel(IrrigationAdvice advice) {
    switch (advice) {
        case IrrigationAdvice::MonitorOnly: return "Monitor only";
        case IrrigationAdvice::PostponeForRain: return "Postpone for rain";
        case IrrigationAdvice::ScheduleIrrigation: return "Schedule irrigation";
        case IrrigationAdvice::IrrigateSoonHeatAlert: return "Irrigate soon: heat alert";
        case IrrigationAdvice::IrrigateImmediately: return "Irrigate immediately";
    }
    return "Unknown";
}

std::string readRequired(const std::string& label) {
    while (true) {
        std::cout << label;
        std::string value;
        std::getline(std::cin, value);
        value = trim(value);
        if (!value.empty()) return value;
        std::cout << "This value is required.\n";
    }
}

int readPositiveInt(const std::string& label) {
    while (true) {
        try {
            const int value = toInt(readRequired(label), "input", 0);
            if (value > 0) return value;
        } catch (const std::exception&) {
        }
        std::cout << "Enter a positive whole number.\n";
    }
}

double readRange(const std::string& label, double minimum, double maximum) {
    while (true) {
        try {
            const double value = toDouble(readRequired(label), "input", 0);
            if (value >= minimum && value <= maximum) return value;
        } catch (const std::exception&) {
        }
        std::cout << "Enter a value from " << minimum << " to " << maximum << ".\n";
    }
}

void printAdvisory(const WeatherAdvisor& advisor, const Field& field) {
    const SoilMoistureReading* moisture = advisor.moistureFor(field.id);
    const WeatherForecast* forecast = advisor.forecastFor(field.id);
    std::cout << "\nField " << field.id << " - " << field.name << " (" << field.cropName << ")\n";
    if (!moisture || !forecast) {
        std::cout << "A moisture reading and forecast are required for an advisory.\n";
        return;
    }
    const Advisory advisory = advisor.advise(field);
    std::cout << "Moisture: " << moisture->moisturePercent << "% | Rain: " << forecast->expectedRainfallMm << " mm in "
              << forecast->forecastWindowHours << " h | Max temperature: " << forecast->maximumTemperatureC << " C\n"
              << "Moisture status: " << moistureLabel(advisory.moistureStatus) << "\n"
              << "Advice: " << adviceLabel(advisory.irrigationAdvice) << "\n"
              << "Reason: " << advisory.reason << "\n";
}

void printDashboard(const WeatherAdvisor& advisor, bool actionOnly) {
    std::cout << "\nWEATHER-AWARE IRRIGATION ADVISORIES\n" << std::string(112, '-') << '\n';
    std::cout << std::left << std::setw(8) << "Field" << std::setw(20) << "Crop" << std::setw(11) << "Moisture"
              << std::setw(14) << "Rain (mm)" << std::setw(11) << "Max temp" << "Advice\n";
    std::size_t shown = 0;
    for (const Field* field : advisor.fields()) {
        const SoilMoistureReading* moisture = advisor.moistureFor(field->id);
        const WeatherForecast* forecast = advisor.forecastFor(field->id);
        if (!moisture || !forecast) continue;
        const Advisory advisory = advisor.advise(*field);
        if (actionOnly && advisory.irrigationAdvice == IrrigationAdvice::MonitorOnly) continue;
        ++shown;
        std::cout << std::left << std::setw(8) << field->id << std::setw(20) << field->cropName
                  << std::setw(11) << (std::to_string(moisture->moisturePercent) + "%")
                  << std::setw(14) << forecast->expectedRainfallMm << std::setw(11) << forecast->maximumTemperatureC
                  << adviceLabel(advisory.irrigationAdvice) << '\n';
    }
    if (shown == 0) std::cout << "No advisories to show.\n";
}

void recordForecastInteractively(WeatherAdvisor& advisor) {
    const int fieldId = readPositiveInt("Field ID: ");
    if (!advisor.findField(fieldId)) {
        std::cout << "Field not found.\n";
        return;
    }
    WeatherForecast forecast;
    forecast.fieldId = fieldId;
    forecast.issuedAt = readRequired("Issued at (YYYY-MM-DDTHH:MM:SS+05:30): ");
    forecast.forecastWindowHours = readPositiveInt("Forecast window in hours (1-168): ");
    if (forecast.forecastWindowHours > 168) {
        std::cout << "Forecast window must not exceed 168 hours.\n";
        return;
    }
    forecast.expectedRainfallMm = readRange("Expected rainfall in mm: ", 0, 1000);
    forecast.maximumTemperatureC = readRange("Maximum temperature in C: ", 0, 60);
    forecast.humidityPercent = readRange("Humidity percentage: ", 0, 100);
    forecast.monsoonCondition = readRequired("Monsoon/weather condition: ");
    advisor.recordForecast(forecast);
    std::cout << "Forecast recorded for this session.\n";
    printAdvisory(advisor, *advisor.findField(fieldId));
}

void printMenu() {
    std::cout << "\n1. View all advisories\n2. View advisories needing action\n3. View one field advisory\n"
              << "4. Record weather forecast\n0. Exit\nChoose an option: ";
}

} // namespace

int main() {
    try {
        const auto crops = loadCrops("data/crop_profiles.csv");
        const auto fields = loadFields("data/fields.csv", crops);
        WeatherAdvisor advisor(fields, crops);
        advisor.loadMoisture("data/soil_moisture_readings.csv");
        advisor.loadForecasts("data/weather_forecasts.csv");

        std::cout << "Smart Crop-Based Irrigation System - Phase 4\n"
                  << "Weather and monsoon advice is based on the latest simulated field forecasts.\n";
        while (true) {
            printMenu();
            std::string choice;
            if (!std::getline(std::cin, choice) || choice == "0") break;
            try {
                if (choice == "1") printDashboard(advisor, false);
                else if (choice == "2") printDashboard(advisor, true);
                else if (choice == "3") {
                    const Field* field = advisor.findField(readPositiveInt("Field ID: "));
                    if (field) printAdvisory(advisor, *field);
                    else std::cout << "Field not found.\n";
                } else if (choice == "4") recordForecastInteractively(advisor);
                else std::cout << "Choose a valid menu option.\n";
            } catch (const std::exception& error) {
                std::cout << "Could not complete request: " << error.what() << '\n';
            }
        }
        std::cout << "Phase 4 session ended.\n";
    } catch (const std::exception& error) {
        std::cerr << "Startup error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
