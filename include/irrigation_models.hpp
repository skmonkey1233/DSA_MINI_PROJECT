#pragma once

#include <string>

struct CropProfile {
    std::string name;
    std::string season;
    double minimumMoisturePercent{};
    double idealMoisturePercent{};
    double priorityWeight{};
    std::string irrigationMethod;
    std::string indiaNote;
};

struct SoilProfile {
    std::string name;
    double waterRetentionFactor{};
    double irrigationMultiplier{};
    std::string indiaNote;
};

struct Farmer {
    int id{};
    std::string name;
    std::string phone;
    std::string state;
    std::string district;
};

struct Field {
    int id{};
    int farmerId{};
    std::string name;
    std::string cropName;
    std::string soilType;
    double areaHectares{};
    std::string state;
    std::string district;
};

struct SoilMoistureReading {
    int fieldId{};
    std::string recordedAt;
    double moisturePercent{};
};

struct WeatherForecast {
    int fieldId{};
    std::string issuedAt;
    int forecastWindowHours{};
    double expectedRainfallMm{};
    double maximumTemperatureC{};
    double humidityPercent{};
    std::string monsoonCondition;
};

struct WaterRequirement {
    int fieldId{};
    double moistureDeficitPercent{};
    double grossWaterLitres{};
    double forecastRainfallLitres{};
    double rainfallCreditLitres{};
    double recommendedWaterLitres{};
};

struct IrrigationTask {
    int fieldId{};
    double recommendedWaterLitres{};
    double priorityScore{};
    std::string moistureStatus;
    std::string priorityReason;
};

struct WaterSource {
    int id{};
    std::string name;
    std::string type;
    double availableWaterLitres{};
    double pumpCapacityLitresPerHour{};
    std::string powerMode;
    bool powerAvailable{};
    int availableStartHour{};
    int availableEndHour{};
};

struct IrrigationAllocation {
    int fieldId{};
    int sourceId{};
    double allocatedWaterLitres{};
    double startHour{};
    double endHour{};
};

struct IrrigationMethodProfile {
    std::string cropName;
    std::string method;
    double applicationEfficiencyPercent{};
    double applicationRateLitresPerHour{};
    std::string indiaRationale;
};
