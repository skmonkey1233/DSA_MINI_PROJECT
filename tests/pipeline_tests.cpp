// Pipeline tests: run the REAL connected phases from include/irrigation_core.hpp
// on the fixed demo data in data/demo_seed and check what each phase hands on.
// Run from the project root.

#include "irrigation_core.hpp"

#include <cmath>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace irrigation;

namespace {

DataPaths demoPaths() {
    DataPaths paths;
    paths.farmers = "data/demo_seed/farmers.csv";
    paths.fields = "data/demo_seed/fields.csv";
    paths.moisture = "data/demo_seed/soil_moisture_readings.csv";
    paths.forecasts = "data/demo_seed/weather_forecasts.csv";
    paths.sources = "data/demo_seed/water_sources.csv";
    return paths;
}

void check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

bool near(double a, double b) { return std::fabs(a - b) < 0.5; }

}  // namespace

int main() {
    const PipelineResult p = runPipeline(demoPaths());
    const std::vector<std::pair<std::string, std::function<void()>>> tests = {
        {"phase 1 -> 2: every field links to a loaded crop and soil", [&] {
             check(p.dataset.crops.size() == 5 && p.dataset.soils.size() == 4, "profile counts");
             for (int id : p.registry.fieldIds) check(p.dataset.crops.count(p.registry.fields.at(id).cropName) == 1, "crop link");
         }},
        {"phase 3: newest reading decides status (104 tomato 48% is critical)", [&] {
             check(p.moisture.byField.at(104).status == MoistureStatus::Critical, "104 status");
             check(p.moisture.byField.at(103).status == MoistureStatus::Safe, "103 status");
         }},
        {"phase 4: critical fields are told to irrigate immediately", [&] {
             check(p.weather.byField.at(104).advice == "Irrigate immediately", "104 advice");
             check(p.weather.byField.at(103).advice == "Monitor only", "103 advice");
         }},
        {"phase 5: water need uses phase 3 deficit and phase 1 soil", [&] {
             check(near(p.water.byField.at(105).recommendedWaterLitres, 127400), "105 litres");  // 7% x 1.4 ha x 10,000 x 1.3
             check(near(p.water.totalLitres, 578400), "total demand");
         }},
        {"phase 6: max-heap pops tasks in score order", [&] {
             check(p.schedule.order.size() == 4, "task count");
             const std::vector<int> expected{104, 101, 102, 105};
             for (std::size_t i = 0; i < expected.size(); ++i) check(p.schedule.order[i].fieldId == expected[i], "heap order");
         }},
        {"phase 7: queue gives each task the earliest feasible pump", [&] {
             check(p.resources.byField.at(104).sourceId == 1 && p.resources.byField.at(101).sourceId == 3, "sources");
             check(p.resources.unallocated.size() == 1 && p.resources.unallocated[0].fieldId == 105, "maize waits");
         }},
        {"phase 8: method runtime comes from phase 5 litres", [&] {
             check(p.methods.byField.at(101).profile.method == "Controlled flooding", "rice method");
             check(std::fabs(p.methods.byField.at(101).runtimeHours - 2.04) < 1e-9, "rice runtime");
         }},
        {"phase 9: dashboard rows carry every phase's result", [&] {
             check(p.rows.size() == 5, "row count");
             for (const auto& r : p.rows) check((r.rank > 0) == (r.water.recommendedWaterLitres > 0), "rank only when water is needed");
         }},
    };
    int passed = 0;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "PASS: " << name << '\n';
            ++passed;
        } catch (const std::exception& error) {
            std::cout << "FAIL: " << name << " (" << error.what() << ")\n";
        }
    }
    std::cout << passed << '/' << tests.size() << " pipeline tests passed.\n";
    return passed == static_cast<int>(tests.size()) ? 0 : 1;
}
