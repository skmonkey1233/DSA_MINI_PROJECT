#include "irrigation_models.hpp"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::vector<std::string> splitCsvLine(const std::string& line) {
    std::vector<std::string> cells;
    std::stringstream stream(line);
    std::string cell;

    while (std::getline(stream, cell, ',')) {
        cells.push_back(cell);
    }
    return cells;
}

double toNumber(const std::string& value, const std::string& fieldName, int lineNumber) {
    try {
        size_t consumed = 0;
        const double number = std::stod(value, &consumed);
        if (consumed != value.size()) {
            throw std::invalid_argument("extra characters");
        }
        return number;
    } catch (const std::exception&) {
        throw std::runtime_error("Invalid " + fieldName + " on line " + std::to_string(lineNumber));
    }
}

std::vector<CropProfile> loadCropProfiles(const std::string& filePath) {
    std::ifstream input(filePath);
    if (!input) {
        throw std::runtime_error("Cannot open " + filePath);
    }

    std::string line;
    std::getline(input, line); // header
    std::vector<CropProfile> crops;
    int lineNumber = 1;

    while (std::getline(input, line)) {
        ++lineNumber;
        if (line.empty()) continue;

        const auto cells = splitCsvLine(line);
        if (cells.size() != 7) {
            throw std::runtime_error("Expected 7 columns in " + filePath + " on line " + std::to_string(lineNumber));
        }

        CropProfile crop{cells[0], cells[1], toNumber(cells[2], "minimum moisture", lineNumber),
                         toNumber(cells[3], "ideal moisture", lineNumber),
                         toNumber(cells[4], "priority weight", lineNumber), cells[5], cells[6]};

        if (crop.name.empty() || crop.minimumMoisturePercent < 0 || crop.idealMoisturePercent > 100 ||
            crop.minimumMoisturePercent >= crop.idealMoisturePercent || crop.priorityWeight <= 0) {
            throw std::runtime_error("Invalid crop profile on line " + std::to_string(lineNumber));
        }
        crops.push_back(crop);
    }
    return crops;
}

std::vector<SoilProfile> loadSoilProfiles(const std::string& filePath) {
    std::ifstream input(filePath);
    if (!input) {
        throw std::runtime_error("Cannot open " + filePath);
    }

    std::string line;
    std::getline(input, line); // header
    std::vector<SoilProfile> soils;
    int lineNumber = 1;

    while (std::getline(input, line)) {
        ++lineNumber;
        if (line.empty()) continue;

        const auto cells = splitCsvLine(line);
        if (cells.size() != 4) {
            throw std::runtime_error("Expected 4 columns in " + filePath + " on line " + std::to_string(lineNumber));
        }

        SoilProfile soil{cells[0], toNumber(cells[1], "water retention factor", lineNumber),
                         toNumber(cells[2], "irrigation multiplier", lineNumber), cells[3]};

        if (soil.name.empty() || soil.waterRetentionFactor <= 0 || soil.waterRetentionFactor > 1 ||
            soil.irrigationMultiplier <= 0) {
            throw std::runtime_error("Invalid soil profile on line " + std::to_string(lineNumber));
        }
        soils.push_back(soil);
    }
    return soils;
}

void printCropProfiles(const std::vector<CropProfile>& crops) {
    std::cout << "\nCROP PROFILES\n";
    std::cout << std::left << std::setw(10) << "Crop" << std::setw(12) << "Season" << std::setw(10) << "Minimum"
              << std::setw(10) << "Ideal" << std::setw(10) << "Priority" << "Method\n";
    std::cout << std::string(68, '-') << '\n';
    for (const auto& crop : crops) {
        std::cout << std::left << std::setw(10) << crop.name << std::setw(12) << crop.season
                  << std::setw(9) << crop.minimumMoisturePercent << '%' << std::setw(9)
                  << crop.idealMoisturePercent << '%' << std::setw(10) << crop.priorityWeight
                  << crop.irrigationMethod << '\n';
    }
}

void printSoilProfiles(const std::vector<SoilProfile>& soils) {
    std::cout << "\nSOIL PROFILES\n";
    std::cout << std::left << std::setw(15) << "Soil" << std::setw(16) << "Water retention"
              << "Irrigation multiplier\n";
    std::cout << std::string(55, '-') << '\n';
    for (const auto& soil : soils) {
        std::cout << std::left << std::setw(15) << soil.name << std::setw(16) << soil.waterRetentionFactor
                  << soil.irrigationMultiplier << '\n';
    }
}

} // namespace

int main() {
    try {
        const auto crops = loadCropProfiles("data/crop_profiles.csv");
        const auto soils = loadSoilProfiles("data/soil_profiles.csv");

        if (crops.empty() || soils.empty()) {
            throw std::runtime_error("Dataset files must contain at least one profile.");
        }

        std::cout << "Smart Crop-Based Irrigation System - Phase 1\n";
        std::cout << "Loaded " << crops.size() << " crop profiles and " << soils.size() << " soil profiles.\n";
        printCropProfiles(crops);
        printSoilProfiles(soils);
    } catch (const std::exception& error) {
        std::cerr << "Dataset error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
