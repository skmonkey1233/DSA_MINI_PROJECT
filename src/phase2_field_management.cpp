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

using CropMap = std::unordered_map<std::string, CropProfile>;
using SoilMap = std::unordered_map<std::string, SoilProfile>;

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
    while (std::getline(stream, cell, ',')) {
        cells.push_back(trim(cell));
    }
    return cells;
}

int toInt(const std::string& value, const std::string& fieldName, int lineNumber) {
    try {
        size_t consumed = 0;
        const int number = std::stoi(value, &consumed);
        if (consumed != value.size()) throw std::invalid_argument("extra characters");
        return number;
    } catch (const std::exception&) {
        throw std::runtime_error("Invalid " + fieldName + " on line " + std::to_string(lineNumber));
    }
}

double toDouble(const std::string& value, const std::string& fieldName, int lineNumber) {
    try {
        size_t consumed = 0;
        const double number = std::stod(value, &consumed);
        if (consumed != value.size()) throw std::invalid_argument("extra characters");
        return number;
    } catch (const std::exception&) {
        throw std::runtime_error("Invalid " + fieldName + " on line " + std::to_string(lineNumber));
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

CropMap loadCrops(const std::string& path) {
    auto input = openCsv(path);
    CropMap crops;
    std::string line;
    int lineNumber = 1;

    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        const auto cells = splitCsvLine(line);
        if (cells.size() != 7) throw std::runtime_error("Expected 7 columns in " + path + " on line " + std::to_string(lineNumber));

        CropProfile crop{cells[0], cells[1], toDouble(cells[2], "minimum moisture", lineNumber),
                         toDouble(cells[3], "ideal moisture", lineNumber),
                         toDouble(cells[4], "priority weight", lineNumber), cells[5], cells[6]};
        if (crop.name.empty() || crop.minimumMoisturePercent < 0 || crop.idealMoisturePercent > 100 ||
            crop.minimumMoisturePercent >= crop.idealMoisturePercent || crop.priorityWeight <= 0 ||
            !crops.emplace(crop.name, crop).second) {
            throw std::runtime_error("Invalid or duplicate crop profile on line " + std::to_string(lineNumber));
        }
    }
    return crops;
}

SoilMap loadSoils(const std::string& path) {
    auto input = openCsv(path);
    SoilMap soils;
    std::string line;
    int lineNumber = 1;

    while (std::getline(input, line)) {
        ++lineNumber;
        if (trim(line).empty()) continue;
        const auto cells = splitCsvLine(line);
        if (cells.size() != 4) throw std::runtime_error("Expected 4 columns in " + path + " on line " + std::to_string(lineNumber));

        SoilProfile soil{cells[0], toDouble(cells[1], "water retention factor", lineNumber),
                         toDouble(cells[2], "irrigation multiplier", lineNumber), cells[3]};
        if (soil.name.empty() || soil.waterRetentionFactor <= 0 || soil.waterRetentionFactor > 1 ||
            soil.irrigationMultiplier <= 0 || !soils.emplace(soil.name, soil).second) {
            throw std::runtime_error("Invalid or duplicate soil profile on line " + std::to_string(lineNumber));
        }
    }
    return soils;
}

class FarmRegistry {
public:
    FarmRegistry(CropMap crops, SoilMap soils) : crops_(std::move(crops)), soils_(std::move(soils)) {}

    void addFarmer(const Farmer& farmer) {
        if (farmer.id <= 0 || farmer.name.empty() || farmer.state.empty() || farmer.district.empty()) {
            throw std::runtime_error("Farmer must have a positive ID, name, state, and district.");
        }
        if (!farmers_.emplace(farmer.id, farmer).second) {
            throw std::runtime_error("Farmer ID " + std::to_string(farmer.id) + " already exists.");
        }
    }

    void addField(const Field& field) {
        if (field.id <= 0 || field.name.empty() || field.areaHectares <= 0 || field.state.empty() || field.district.empty()) {
            throw std::runtime_error("Field must have a positive ID, name, area, state, and district.");
        }
        if (farmers_.find(field.farmerId) == farmers_.end()) {
            throw std::runtime_error("Field " + std::to_string(field.id) + " references an unknown farmer ID.");
        }
        if (crops_.find(field.cropName) == crops_.end()) {
            throw std::runtime_error("Field " + std::to_string(field.id) + " references an unknown crop: " + field.cropName);
        }
        if (soils_.find(field.soilType) == soils_.end()) {
            throw std::runtime_error("Field " + std::to_string(field.id) + " references an unknown soil type: " + field.soilType);
        }
        if (!fields_.emplace(field.id, field).second) {
            throw std::runtime_error("Field ID " + std::to_string(field.id) + " already exists.");
        }
    }

    void loadFarmers(const std::string& path) {
        auto input = openCsv(path);
        std::string line;
        int lineNumber = 1;
        while (std::getline(input, line)) {
            ++lineNumber;
            if (trim(line).empty()) continue;
            const auto cells = splitCsvLine(line);
            if (cells.size() != 5) throw std::runtime_error("Expected 5 columns in " + path + " on line " + std::to_string(lineNumber));
            addFarmer({toInt(cells[0], "farmer ID", lineNumber), cells[1], cells[2], cells[3], cells[4]});
        }
    }

    void loadFields(const std::string& path) {
        auto input = openCsv(path);
        std::string line;
        int lineNumber = 1;
        while (std::getline(input, line)) {
            ++lineNumber;
            if (trim(line).empty()) continue;
            const auto cells = splitCsvLine(line);
            if (cells.size() != 8) throw std::runtime_error("Expected 8 columns in " + path + " on line " + std::to_string(lineNumber));
            addField({toInt(cells[0], "field ID", lineNumber), toInt(cells[1], "farmer ID", lineNumber), cells[2], cells[3],
                      cells[4], toDouble(cells[5], "area", lineNumber), cells[6], cells[7]});
        }
    }

    const Farmer* findFarmer(int farmerId) const {
        const auto found = farmers_.find(farmerId);
        return found == farmers_.end() ? nullptr : &found->second;
    }

    const Field* findField(int fieldId) const {
        const auto found = fields_.find(fieldId);
        return found == fields_.end() ? nullptr : &found->second;
    }

    std::vector<const Field*> fieldsForFarmer(int farmerId) const {
        std::vector<const Field*> result;
        for (const auto& [id, field] : fields_) {
            if (field.farmerId == farmerId) result.push_back(&field);
        }
        sortFields(result);
        return result;
    }

    std::vector<const Farmer*> farmers() const {
        std::vector<const Farmer*> result;
        for (const auto& [id, farmer] : farmers_) result.push_back(&farmer);
        std::sort(result.begin(), result.end(), [](const Farmer* left, const Farmer* right) { return left->id < right->id; });
        return result;
    }

    std::vector<const Field*> fields() const {
        std::vector<const Field*> result;
        for (const auto& [id, field] : fields_) result.push_back(&field);
        sortFields(result);
        return result;
    }

    const CropMap& crops() const { return crops_; }
    const SoilMap& soils() const { return soils_; }
    std::size_t farmerCount() const { return farmers_.size(); }
    std::size_t fieldCount() const { return fields_.size(); }

private:
    static void sortFields(std::vector<const Field*>& fields) {
        std::sort(fields.begin(), fields.end(), [](const Field* left, const Field* right) { return left->id < right->id; });
    }

    CropMap crops_;
    SoilMap soils_;
    std::unordered_map<int, Farmer> farmers_;
    std::unordered_map<int, Field> fields_;
};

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
        const std::string input = readRequired(label);
        try {
            const int value = toInt(input, "input", 0);
            if (value > 0) return value;
        } catch (const std::exception&) {
        }
        std::cout << "Enter a positive whole number.\n";
    }
}

double readPositiveDouble(const std::string& label) {
    while (true) {
        const std::string input = readRequired(label);
        try {
            const double value = toDouble(input, "input", 0);
            if (value > 0) return value;
        } catch (const std::exception&) {
        }
        std::cout << "Enter a positive number.\n";
    }
}

void printFarmers(const FarmRegistry& registry) {
    std::cout << "\nFARMERS\n" << std::string(76, '-') << '\n';
    std::cout << std::left << std::setw(7) << "ID" << std::setw(22) << "Name" << std::setw(14) << "Phone"
              << std::setw(18) << "State" << "District\n";
    for (const Farmer* farmer : registry.farmers()) {
        std::cout << std::left << std::setw(7) << farmer->id << std::setw(22) << farmer->name << std::setw(14)
                  << farmer->phone << std::setw(18) << farmer->state << farmer->district << '\n';
    }
}

void printField(const FarmRegistry& registry, const Field& field) {
    const Farmer* farmer = registry.findFarmer(field.farmerId);
    const auto crop = registry.crops().at(field.cropName);
    const auto soil = registry.soils().at(field.soilType);
    std::cout << "\nField ID: " << field.id << "\n"
              << "Field name: " << field.name << "\n"
              << "Farmer: " << farmer->name << " (ID " << farmer->id << ")\n"
              << "Location: " << field.district << ", " << field.state << "\n"
              << "Area: " << std::fixed << std::setprecision(2) << field.areaHectares << " hectares\n"
              << "Crop: " << crop.name << " | Season: " << crop.season << " | Ideal moisture: "
              << crop.idealMoisturePercent << "%\n"
              << "Soil: " << soil.name << " | Irrigation multiplier: " << soil.irrigationMultiplier << "\n";
}

void printFields(const FarmRegistry& registry, const std::vector<const Field*>& fields) {
    if (fields.empty()) {
        std::cout << "No fields found.\n";
        return;
    }
    std::cout << "\nFIELDS\n" << std::string(94, '-') << '\n';
    std::cout << std::left << std::setw(8) << "ID" << std::setw(24) << "Field" << std::setw(20) << "Farmer"
              << std::setw(12) << "Crop" << std::setw(16) << "Soil" << "Area (ha)\n";
    for (const Field* field : fields) {
        const Farmer* farmer = registry.findFarmer(field->farmerId);
        std::cout << std::left << std::setw(8) << field->id << std::setw(24) << field->name << std::setw(20)
                  << farmer->name << std::setw(12) << field->cropName << std::setw(16) << field->soilType
                  << std::fixed << std::setprecision(2) << field->areaHectares << '\n';
    }
}

void printAllowedProfiles(const FarmRegistry& registry) {
    std::vector<std::string> cropNames;
    std::vector<std::string> soilNames;
    for (const auto& [name, crop] : registry.crops()) cropNames.push_back(name);
    for (const auto& [name, soil] : registry.soils()) soilNames.push_back(name);
    std::sort(cropNames.begin(), cropNames.end());
    std::sort(soilNames.begin(), soilNames.end());
    std::cout << "Available crops: ";
    for (std::size_t i = 0; i < cropNames.size(); ++i) std::cout << (i == 0 ? "" : ", ") << cropNames[i];
    std::cout << "\nAvailable soils: ";
    for (std::size_t i = 0; i < soilNames.size(); ++i) std::cout << (i == 0 ? "" : ", ") << soilNames[i];
    std::cout << "\n";
}

void addFarmerInteractively(FarmRegistry& registry) {
    Farmer farmer;
    farmer.id = readPositiveInt("Farmer ID: ");
    farmer.name = readRequired("Farmer name: ");
    farmer.phone = readRequired("Phone number: ");
    farmer.state = readRequired("State: ");
    farmer.district = readRequired("District: ");
    registry.addFarmer(farmer);
    std::cout << "Farmer added successfully.\n";
}

void addFieldInteractively(FarmRegistry& registry) {
    printAllowedProfiles(registry);
    Field field;
    field.id = readPositiveInt("Field ID: ");
    field.farmerId = readPositiveInt("Existing farmer ID: ");
    field.name = readRequired("Field name: ");
    field.cropName = readRequired("Crop name (exactly as listed): ");
    field.soilType = readRequired("Soil type (exactly as listed): ");
    field.areaHectares = readPositiveDouble("Area in hectares: ");
    field.state = readRequired("State: ");
    field.district = readRequired("District: ");
    registry.addField(field);
    std::cout << "Field added successfully.\n";
}

void printMenu() {
    std::cout << "\n1. List farmers\n2. List fields\n3. View field by ID\n4. View fields for farmer\n"
              << "5. Add farmer\n6. Add field\n0. Exit\nChoose an option: ";
}

} // namespace

int main() {
    try {
        FarmRegistry registry(loadCrops("data/crop_profiles.csv"), loadSoils("data/soil_profiles.csv"));
        registry.loadFarmers("data/farmers.csv");
        registry.loadFields("data/fields.csv");

        std::cout << "Smart Crop-Based Irrigation System - Phase 2\n"
                  << "Loaded " << registry.farmerCount() << " farmers and " << registry.fieldCount()
                  << " validated fields.\n";

        while (true) {
            printMenu();
            std::string choice;
            if (!std::getline(std::cin, choice)) break;

            try {
                if (choice == "0") break;
                if (choice == "1") printFarmers(registry);
                else if (choice == "2") printFields(registry, registry.fields());
                else if (choice == "3") {
                    const Field* field = registry.findField(readPositiveInt("Field ID: "));
                    if (field) printField(registry, *field);
                    else std::cout << "Field not found.\n";
                } else if (choice == "4") {
                    const int farmerId = readPositiveInt("Farmer ID: ");
                    if (!registry.findFarmer(farmerId)) std::cout << "Farmer not found.\n";
                    else printFields(registry, registry.fieldsForFarmer(farmerId));
                } else if (choice == "5") addFarmerInteractively(registry);
                else if (choice == "6") addFieldInteractively(registry);
                else std::cout << "Choose a valid menu option.\n";
            } catch (const std::exception& error) {
                std::cout << "Could not complete request: " << error.what() << '\n';
            }
        }
        std::cout << "Phase 2 session ended.\n";
    } catch (const std::exception& error) {
        std::cerr << "Startup error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
