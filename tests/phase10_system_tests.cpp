#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <queue>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr double kLitresPerHectarePerMoisturePercent = 10000.0;
constexpr double kLitresPerHectarePerRainfallMm = 10000.0;
constexpr double kEffectiveRainfallFactor = 0.75;

enum class MoistureStatus { Safe, NeedsWater, Critical };
enum class Advice { Monitor, PostponeForRain, Schedule, IrrigateSoonHeat, IrrigateImmediately };

struct Crop {
    double minimumMoisture;
    double idealMoisture;
    double priorityWeight;
};

struct FieldInput {
    int id;
    Crop crop;
    double areaHectares;
    double soilMultiplier;
    double moisture;
    double expectedRainMm;
    int forecastHours;
    double maxTemperatureC;
};

struct Task {
    int fieldId;
    double waterLitres;
    double priorityScore;
};

struct HigherPriority {
    bool operator()(const Task& left, const Task& right) const {
        if (left.priorityScore == right.priorityScore) return left.fieldId > right.fieldId;
        return left.priorityScore < right.priorityScore;
    }
};

struct Source {
    double availableLitres;
    double pumpCapacityLph;
    bool powerAvailable;
    double startHour;
    double endHour;
};

struct AllocationResult {
    std::vector<Task> allocated;
    std::vector<Task> unallocated;
};

bool closeTo(double left, double right) { return std::abs(left - right) < 0.001; }

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

MoistureStatus statusFor(const FieldInput& field) {
    if (field.moisture >= field.crop.idealMoisture) return MoistureStatus::Safe;
    if (field.moisture < field.crop.minimumMoisture) return MoistureStatus::Critical;
    return MoistureStatus::NeedsWater;
}

double waterRequirement(const FieldInput& field) {
    const double deficit = std::max(0.0, field.crop.idealMoisture - field.moisture);
    const double gross = deficit * field.areaHectares * kLitresPerHectarePerMoisturePercent * field.soilMultiplier;
    if (statusFor(field) == MoistureStatus::Critical) return gross;
    if (statusFor(field) == MoistureStatus::Safe) return 0;
    const double effectiveRain = field.expectedRainMm * field.areaHectares * kLitresPerHectarePerRainfallMm * kEffectiveRainfallFactor;
    return std::max(0.0, gross - std::min(gross, effectiveRain));
}

Advice adviceFor(const FieldInput& field) {
    const MoistureStatus status = statusFor(field);
    if (status == MoistureStatus::Critical) return Advice::IrrigateImmediately;
    if (status == MoistureStatus::Safe) return Advice::Monitor;
    if (field.forecastHours <= 24 && field.expectedRainMm >= 10) return Advice::PostponeForRain;
    if (field.maxTemperatureC >= 38 && field.expectedRainMm < 5) return Advice::IrrigateSoonHeat;
    return Advice::Schedule;
}

Task makeTask(const FieldInput& field) {
    const double deficit = std::max(0.0, field.crop.idealMoisture - field.moisture);
    double score = deficit * field.crop.priorityWeight * 10;
    if (statusFor(field) == MoistureStatus::Critical) score += 100;
    score += std::max(0.0, field.maxTemperatureC - 30) * 2;
    if (statusFor(field) != MoistureStatus::Critical && field.forecastHours <= 24) {
        score -= std::min(30.0, field.expectedRainMm * 1.5);
    }
    return {field.id, waterRequirement(field), std::max(0.0, score)};
}

std::vector<Task> schedule(std::vector<FieldInput> fields) {
    std::priority_queue<Task, std::vector<Task>, HigherPriority> heap;
    for (const auto& field : fields) {
        Task task = makeTask(field);
        if (task.waterLitres > 0) heap.push(task);
    }
    std::vector<Task> ordered;
    while (!heap.empty()) { ordered.push_back(heap.top()); heap.pop(); }
    return ordered;
}

AllocationResult allocate(const std::vector<Task>& tasks, Source source) {
    AllocationResult result;
    double nextHour = source.startHour;
    for (const auto& task : tasks) {
        const double duration = task.waterLitres / source.pumpCapacityLph;
        if (source.powerAvailable && source.availableLitres >= task.waterLitres && nextHour + duration <= source.endHour) {
            result.allocated.push_back(task);
            source.availableLitres -= task.waterLitres;
            nextHour += duration;
        } else {
            result.unallocated.push_back(task);
        }
    }
    return result;
}

void testCriticalIgnoresForecastRain() {
    const FieldInput rice{101, {70, 85, 1.5}, 1.2, 1.0, 68, 18, 12, 33};
    require(statusFor(rice) == MoistureStatus::Critical, "Rice field should be critical");
    require(adviceFor(rice) == Advice::IrrigateImmediately, "Critical field must not wait for rain");
    require(closeTo(waterRequirement(rice), 204000), "Critical rice requirement should be 204000 L");
}

void testRainPostponesNonCriticalIrrigation() {
    const FieldInput cotton{102, {45, 60, 1.4}, 2.0, 0.9, 53, 14, 18, 31};
    require(statusFor(cotton) == MoistureStatus::NeedsWater, "Cotton field should need water");
    require(adviceFor(cotton) == Advice::PostponeForRain, "Near-term rain should postpone non-critical irrigation");
    require(closeTo(waterRequirement(cotton), 0), "Rain should cover cotton water requirement");
}

void testPriorityQueueOrder() {
    const std::vector<FieldInput> fields{
        {101, {70, 85, 1.5}, 1.2, 1.0, 68, 18, 12, 33},
        {104, {55, 70, 1.45}, 0.5, 1.1, 48, 1, 24, 39},
        {105, {50, 65, 1.3}, 1.4, 1.3, 58, 3, 12, 40},
    };
    const auto ordered = schedule(fields);
    require(ordered.size() == 3, "Three fields should require water");
    require(ordered[0].fieldId == 104 && ordered[1].fieldId == 101 && ordered[2].fieldId == 105,
            "Priority queue order should be 104, 101, 105");
}

void testLimitedWaterPreservesHigherPriorityTask() {
    const std::vector<Task> tasks{{1, 150, 100}, {2, 100, 50}};
    const AllocationResult result = allocate(tasks, {200, 100, true, 6, 10});
    require(result.allocated.size() == 1 && result.allocated[0].fieldId == 1, "Higher-priority task should be allocated first");
    require(result.unallocated.size() == 1 && result.unallocated[0].fieldId == 2, "Lower-priority task should remain unallocated");
}

void testUnavailablePumpBlocksAllocation() {
    const AllocationResult result = allocate({{7, 75, 90}}, {500, 100, false, 6, 12});
    require(result.allocated.empty(), "Unavailable pump must not allocate water");
    require(result.unallocated.size() == 1, "Task should be reported as unallocated");
}

} // namespace

int main() {
    const std::vector<std::pair<std::string, std::function<void()>>> tests{
        {"critical moisture overrides forecast rain", testCriticalIgnoresForecastRain},
        {"forecast rain postpones non-critical irrigation", testRainPostponesNonCriticalIrrigation},
        {"priority queue orders irrigation tasks", testPriorityQueueOrder},
        {"limited water preserves priority", testLimitedWaterPreservesHigherPriorityTask},
        {"unavailable pump blocks allocation", testUnavailablePumpBlocksAllocation},
    };

    int passed = 0;
    for (const auto& [name, test] : tests) {
        try {
            test();
            ++passed;
            std::cout << "PASS: " << name << '\n';
        } catch (const std::exception& error) {
            std::cerr << "FAIL: " << name << " - " << error.what() << '\n';
        }
    }
    std::cout << passed << "/" << tests.size() << " tests passed.\n";
    return passed == static_cast<int>(tests.size()) ? 0 : 1;
}
