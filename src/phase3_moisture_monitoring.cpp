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

enum class MoistureStatus { Safe, NeedsWater, Critical };

struct Assessment {
    MoistureStatus status;
    double moistureDeficit{};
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

class MoistureMonitor {
public:
    MoistureMonitor(std::unordered_map<int, Field> fields, std::unordered_map<std::string, CropProfile> crops)
        : fields_(std::move(fields)), crops_(std::move(crops)) {}

    void record(const SoilMoistureReading& reading) {
        if (fields_.find(reading.fieldId) == fields_.end()) {
            throw std::runtime_error("Unknown field ID " + std::to_string(reading.fieldId));
        }
        if (reading.recordedAt.empty() || reading.moisturePercent < 0 || reading.moisturePercent > 100) {
            throw std::runtime_error("A reading needs an ISO timestamp and moisture between 0 and 100 percent.");
        }
        const auto existing = latestReadings_.find(reading.fieldId);
        if (existing != latestReadings_.end() && reading.recordedAt < existing->second.recordedAt) {
            throw std::runtime_error("Cannot replace the latest reading with an older timestamp.");
        }
        latestReadings_[reading.fieldId] = reading;
    }

    void loadReadings(const std::string& path) {
        auto input = openCsv(path);
        std::string line;
        int lineNumber = 1;
        while (std::getline(input, line)) {
            ++lineNumber;
            if (trim(line).empty()) continue;
            const auto cells = splitCsvLine(line);
            if (cells.size() != 3) throw std::runtime_error("Expected 3 columns in " + path + " on line " + std::to_string(lineNumber));
            record({toInt(cells[0], "field ID", lineNumber), cells[1], toDouble(cells[2], "soil moisture", lineNumber)});
        }
    }

    const Field* findField(int fieldId) const {
        const auto found = fields_.find(fieldId);
        return found == fields_.end() ? nullptr : &found->second;
    }

    const SoilMoistureReading* latestReading(int fieldId) const {
        const auto found = latestReadings_.find(fieldId);
        return found == latestReadings_.end() ? nullptr : &found->second;
    }

    const CropProfile& cropFor(const Field& field) const { return crops_.at(field.cropName); }

    Assessment assess(const Field& field, const SoilMoistureReading& reading) const {
        const CropProfile& crop = cropFor(field);
        if (reading.moisturePercent >= crop.idealMoisturePercent) return {MoistureStatus::Safe, 0};
        const double deficit = crop.idealMoisturePercent - reading.moisturePercent;
        if (reading.moisturePercent < crop.minimumMoisturePercent) return {MoistureStatus::Critical, deficit};
        return {MoistureStatus::NeedsWater, deficit};
    }

    std::vector<const Field*> fields() const {
        std::vector<const Field*> result;
        for (const auto& [id, field] : fields_) result.push_back(&field);
        std::sort(result.begin(), result.end(), [](const Field* left, const Field* right) { return left->id < right->id; });
        return result;
    }

    std::size_t readingCount() const { return latestReadings_.size(); }

private:
    std::unordered_map<int, Field> fields_;
    std::unordered_map<std::string, CropProfile> crops_;
    std::unordered_map<int, SoilMoistureReading> latestReadings_;
};

std::string statusLabel(MoistureStatus status) {
    switch (status) {
        case MoistureStatus::Safe: return "Safe";
        case MoistureStatus::NeedsWater: return "Needs Water";
        case MoistureStatus::Critical: return "Critical";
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

double readPercentage(const std::string& label) {
    while (true) {
        try {
            const double value = toDouble(readRequired(label), "input", 0);
            if (value >= 0 && value <= 100) return value;
        } catch (const std::exception&) {
        }
        std::cout << "Enter a value from 0 to 100.\n";
    }
}

void printAssessment(const MoistureMonitor& monitor, const Field& field) {
    const SoilMoistureReading* reading = monitor.latestReading(field.id);
    const CropProfile& crop = monitor.cropFor(field);
    std::cout << "\nField " << field.id << " - " << field.name << "\n"
              << "Crop: " << crop.name << " | Moisture range: " << crop.minimumMoisturePercent << "% to "
              << crop.idealMoisturePercent << "%\n";
    if (!reading) {
        std::cout << "Status: No sensor reading available.\n";
        return;
    }

    const Assessment assessment = monitor.assess(field, *reading);
    std::cout << "Latest reading: " << reading->moisturePercent << "% at " << reading->recordedAt << "\n"
              << "Status: " << statusLabel(assessment.status) << "\n"
              << "Moisture deficit to ideal: " << assessment.moistureDeficit << "%\n";
}

void printDashboard(const MoistureMonitor& monitor, bool criticalOnly) {
    std::size_t safe = 0;
    std::size_t needsWater = 0;
    std::size_t critical = 0;
    std::vector<const Field*> selected;

    for (const Field* field : monitor.fields()) {
        const SoilMoistureReading* reading = monitor.latestReading(field->id);
        if (!reading) continue;
        const MoistureStatus status = monitor.assess(*field, *reading).status;
        if (status == MoistureStatus::Safe) ++safe;
        else if (status == MoistureStatus::NeedsWater) ++needsWater;
        else ++critical;
        if (!criticalOnly || status == MoistureStatus::Critical) selected.push_back(field);
    }

    std::cout << "\nSOIL MOISTURE DASHBOARD\n" << std::string(100, '-') << '\n';
    std::cout << std::left << std::setw(8) << "Field" << std::setw(24) << "Name" << std::setw(12) << "Crop"
              << std::setw(12) << "Moisture" << std::setw(16) << "Status" << "Deficit to ideal\n";
    for (const Field* field : selected) {
        const SoilMoistureReading* reading = monitor.latestReading(field->id);
        const Assessment assessment = monitor.assess(*field, *reading);
        std::cout << std::left << std::setw(8) << field->id << std::setw(24) << field->name << std::setw(12)
                  << field->cropName << std::setw(11) << (std::to_string(reading->moisturePercent) + "%")
                  << std::setw(16) << statusLabel(assessment.status) << assessment.moistureDeficit << "%\n";
    }
    if (selected.empty()) std::cout << "No matching readings.\n";
    if (!criticalOnly) {
        std::cout << "\nSummary: " << safe << " safe, " << needsWater << " need water, " << critical << " critical.\n";
    }
}

void recordReadingInteractively(MoistureMonitor& monitor) {
    const int fieldId = readPositiveInt("Field ID: ");
    if (!monitor.findField(fieldId)) {
        std::cout << "Field not found.\n";
        return;
    }
    const std::string timestamp = readRequired("Timestamp (YYYY-MM-DDTHH:MM:SS+05:30): ");
    const double moisture = readPercentage("Soil moisture percentage: ");
    monitor.record({fieldId, timestamp, moisture});
    std::cout << "Reading recorded for this session.\n";
    printAssessment(monitor, *monitor.findField(fieldId));
}

void printMenu() {
    std::cout << "\n1. View all field statuses\n2. View one field status\n3. View critical fields\n"
              << "4. Record a moisture reading\n0. Exit\nChoose an option: ";
}

} // namespace

int main() {
    try {
        const auto crops = loadCrops("data/crop_profiles.csv");
        const auto fields = loadFields("data/fields.csv", crops);
        MoistureMonitor monitor(fields, crops);
        monitor.loadReadings("data/soil_moisture_readings.csv");

        std::cout << "Smart Crop-Based Irrigation System - Phase 3\n"
                  << "Loaded " << monitor.readingCount() << " latest soil-moisture readings.\n";
        while (true) {
            printMenu();
            std::string choice;
            if (!std::getline(std::cin, choice) || choice == "0") break;
            try {
                if (choice == "1") printDashboard(monitor, false);
                else if (choice == "2") {
                    const Field* field = monitor.findField(readPositiveInt("Field ID: "));
                    if (field) printAssessment(monitor, *field);
                    else std::cout << "Field not found.\n";
                } else if (choice == "3") printDashboard(monitor, true);
                else if (choice == "4") recordReadingInteractively(monitor);
                else std::cout << "Choose a valid menu option.\n";
            } catch (const std::exception& error) {
                std::cout << "Could not complete request: " << error.what() << '\n';
            }
        }
        std::cout << "Phase 3 session ended.\n";
    } catch (const std::exception& error) {
        std::cerr << "Startup error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
