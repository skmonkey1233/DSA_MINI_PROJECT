// Phase 9: integrated dashboard.
//
// Runs the connected pipeline from include/irrigation_core.hpp: every phase
// receives the previous phases' output and passes its own result on.
//
//   phase9_dashboard                 all phases, then the final dashboard
//   phase9_dashboard --phase 6       run phases 1-6 and show what phase 6 produced
//   phase9_dashboard --json          machine-readable result (used by the web dashboard)
//   phase9_dashboard --export-report also write daily_irrigation_report.csv

#include "irrigation_core.hpp"

#include <iomanip>
#include <iostream>
#include <string>

using namespace irrigation;

namespace {

std::string timeLabel(double hour) {
    int h = static_cast<int>(hour);
    int m = static_cast<int>((hour - h) * 60 + 0.5);
    if (m == 60) { ++h; m = 0; }
    std::ostringstream text;
    text << std::setfill('0') << std::setw(2) << h << ':' << std::setw(2) << m;
    return text.str();
}

std::string litres(double value) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(0) << value << " L";
    return out.str();
}

void heading(int phase, const std::string& title, const std::string& input, const std::string& ds) {
    std::cout << "\n=== PHASE " << phase << ": " << title << " ===\n"
              << "    input : " << input << "\n"
              << "    uses  : " << ds << "\n";
}

void printPhase(int phase, const PipelineResult& p) {
    std::cout << std::fixed;
    switch (phase) {
    case 1:
        heading(1, "Crop and soil dataset", "data/crop_profiles.csv, soil_profiles.csv, irrigation_method_profiles.csv",
                "unordered_map<string, Profile>");
        std::cout << "    output: " << p.dataset.crops.size() << " crops, " << p.dataset.soils.size() << " soils, "
                  << p.dataset.methods.size() << " method profiles -> Phase 2\n";
        break;
    case 2:
        heading(2, "Farmers and fields", "Phase 1 crop/soil maps + data/farmers.csv, fields.csv", "unordered_map<int, Field>");
        for (int id : p.registry.fieldIds) {
            const Field& f = p.registry.fields.at(id);
            std::cout << "    " << id << "  " << std::left << std::setw(22) << f.name << std::setw(8) << f.cropName << std::setw(15)
                      << f.soilType << std::right << std::setprecision(2) << f.areaHectares << " ha  farmer "
                      << p.registry.farmers.at(f.farmerId).name << '\n';
        }
        std::cout << "    output: " << p.registry.fields.size() << " validated fields -> Phase 3\n";
        break;
    case 3:
        heading(3, "Soil-moisture monitoring", "Phase 2 fields + Phase 1 thresholds + latest sensor reading", "unordered_map<int, Reading>");
        for (int id : p.registry.fieldIds) {
            const auto& m = p.moisture.byField.at(id);
            std::cout << "    " << id << "  moisture " << std::setprecision(1) << std::setw(5) << m.reading.moisturePercent << "%  "
                      << std::left << std::setw(12) << statusText(m.status) << std::right << " deficit " << m.deficitPercent << "%\n";
        }
        std::cout << "    output: status + deficit per field -> Phases 4, 5, 6\n";
        break;
    case 4:
        heading(4, "Weather advisory", "Phase 3 status + latest forecast", "unordered_map<int, Forecast>");
        for (int id : p.registry.fieldIds) {
            const auto& w = p.weather.byField.at(id);
            std::cout << "    " << id << "  rain " << std::setprecision(1) << std::setw(5) << w.forecast.expectedRainfallMm << " mm  "
                      << std::setw(5) << w.forecast.maximumTemperatureC << " C  -> " << w.advice << '\n';
        }
        std::cout << "    output: forecast + advice per field -> Phases 5, 6\n";
        break;
    case 5:
        heading(5, "Water requirement", "Phase 3 deficit + Phase 4 rain + Phase 1 soil multiplier", "linear scan O(n)");
        for (int id : p.registry.fieldIds) {
            const auto& w = p.water.byField.at(id);
            std::cout << "    " << id << "  gross " << std::setw(10) << litres(w.grossWaterLitres) << "  rain credit " << std::setw(10)
                      << litres(w.rainfallCreditLitres) << "  need " << litres(w.recommendedWaterLitres) << '\n';
        }
        std::cout << "    output: total demand " << litres(p.water.totalLitres) << " -> Phase 6\n";
        break;
    case 6:
        heading(6, "Priority scheduler", "Phase 5 litres + Phase 3 status + Phase 4 weather", "std::priority_queue (max-heap)");
        for (std::size_t i = 0; i < p.schedule.order.size(); ++i) {
            const auto& t = p.schedule.order[i];
            std::cout << "    #" << (i + 1) << "  field " << t.fieldId << "  score " << std::setprecision(1) << std::setw(6) << t.priorityScore
                      << "  " << litres(t.recommendedWaterLitres) << "  (" << t.priorityReason << ")\n";
        }
        std::cout << "    output: " << p.schedule.order.size() << " tasks in priority order -> Phase 7 queue\n";
        break;
    case 7:
        heading(7, "Water sources and pumps", "Phase 6 order (FIFO queue) + data/water_sources.csv", "std::queue + greedy choice");
        for (const auto& a : p.resources.allocations) {
            std::cout << "    field " << a.fieldId << "  source " << a.sourceId << "  " << timeLabel(a.startHour) << "-" << timeLabel(a.endHour)
                      << "  " << litres(a.allocatedWaterLitres) << '\n';
        }
        for (const auto& t : p.resources.unallocated) std::cout << "    field " << t.fieldId << "  NOT ALLOCATED (" << litres(t.recommendedWaterLitres) << ")\n";
        for (const auto& s : p.resources.sources) std::cout << "    " << s.source.name << ": " << litres(s.remainingWaterLitres) << " left\n";
        std::cout << "    output: pump + time slot per task -> Phase 9\n";
        break;
    case 8:
        heading(8, "Irrigation methods", "Phase 1 method profiles + Phase 5 litres", "unordered_map lookup");
        for (int id : p.registry.fieldIds) {
            const auto& m = p.methods.byField.at(id);
            std::cout << "    " << id << "  " << std::left << std::setw(20) << m.profile.method << std::right << std::setprecision(0)
                      << m.profile.applicationEfficiencyPercent << "% efficient  runtime " << std::setprecision(2) << m.runtimeHours << " h\n";
        }
        std::cout << "    output: method + runtime per field -> Phase 9\n";
        break;
    default:
        break;
    }
}

void printDashboard(const PipelineResult& p) {
    int safe = 0, needs = 0, critical = 0, allocated = 0;
    for (const auto& r : p.rows) {
        safe += r.moisture.status == MoistureStatus::Safe;
        needs += r.moisture.status == MoistureStatus::NeedsWater;
        critical += r.moisture.status == MoistureStatus::Critical;
        allocated += r.allocated;
    }
    std::cout << "\n=== PHASE 9: SMART CROP-BASED IRRIGATION DASHBOARD ===\n"
              << "Fields: " << p.rows.size() << " | Safe: " << safe << " | Need water: " << needs << " | Critical: " << critical
              << " | Allocated tasks: " << allocated << " | Total water: " << std::fixed << std::setprecision(0) << p.water.totalLitres << " L\n\n";
    std::cout << std::left << std::setw(6) << "Rank" << std::setw(7) << "Field" << std::setw(12) << "Crop" << std::setw(13) << "Status"
              << std::setw(10) << "Moisture" << std::setw(10) << "Rain" << std::setw(10) << "Temp" << std::setw(12) << "Water (L)"
              << std::setw(20) << "Method" << std::setw(9) << "Source" << "Time\n";
    for (const auto& r : p.rows) {
        std::ostringstream moist, rain, temp;
        moist << std::fixed << std::setprecision(1) << r.moisture.reading.moisturePercent << '%';
        rain << r.weather.forecast.expectedRainfallMm;
        temp << r.weather.forecast.maximumTemperatureC;
        const std::string time = r.allocated ? timeLabel(r.allocation.startHour) + "-" + timeLabel(r.allocation.endHour) : "Not allocated";
        std::cout << std::left << std::setw(6) << (r.rank ? std::to_string(r.rank) : "-") << std::setw(7) << r.field.id << std::setw(12)
                  << r.field.cropName << std::setw(13) << statusText(r.moisture.status) << std::setw(10) << moist.str() << std::setw(10)
                  << rain.str() << std::setw(10) << temp.str() << std::setw(12) << std::fixed << std::setprecision(0)
                  << r.water.recommendedWaterLitres << std::setw(20) << r.method.profile.method << std::setw(9)
                  << (r.allocated ? std::to_string(r.allocation.sourceId) : "-") << time << '\n';
    }
    std::cout << "\nRemaining source water: ";
    for (std::size_t i = 0; i < p.resources.sources.size(); ++i) {
        std::cout << (i ? " | " : "") << p.resources.sources[i].source.name << " " << std::fixed << std::setprecision(0)
                  << p.resources.sources[i].remainingWaterLitres << " L";
    }
    std::cout << '\n';
}

std::string jsonText(const std::string& value) {
    std::string out = "\"";
    for (const char c : value) {
        if (c == '"' || c == '\\') out += '\\';
        if (static_cast<unsigned char>(c) < 0x20) continue;
        out += c;
    }
    return out + "\"";
}

// One object per field with the output of every phase, used by the web dashboard.
void printJson(const PipelineResult& p) {
    double allocatedLitres = 0;
    for (const auto& a : p.resources.allocations) allocatedLitres += a.allocatedWaterLitres;
    std::cout << std::setprecision(10) << "{\"phases\":{\"p1_crops\":" << p.dataset.crops.size() << ",\"p1_soils\":" << p.dataset.soils.size()
              << ",\"p2_fields\":" << p.registry.fields.size() << ",\"p2_farmers\":" << p.registry.farmers.size()
              << ",\"p5_demand\":" << p.water.totalLitres << ",\"p6_tasks\":" << p.schedule.order.size()
              << ",\"p7_allocated\":" << p.resources.allocations.size() << ",\"p7_unallocated\":" << p.resources.unallocated.size() << "},\"rows\":[";
    for (std::size_t i = 0; i < p.rows.size(); ++i) {
        const auto& r = p.rows[i];
        std::cout << (i ? "," : "") << "{\"field_id\":" << r.field.id << ",\"crop\":" << jsonText(r.field.cropName)
                  << ",\"moisture\":" << r.moisture.reading.moisturePercent << ",\"status\":" << jsonText(statusText(r.moisture.status))
                  << ",\"advice\":" << jsonText(r.weather.advice) << ",\"gross\":" << r.water.grossWaterLitres
                  << ",\"credit\":" << r.water.rainfallCreditLitres << ",\"water\":" << r.water.recommendedWaterLitres
                  << ",\"score\":" << r.priorityScore << ",\"rank\":" << r.rank
                  << ",\"source_id\":" << (r.allocated ? r.allocation.sourceId : 0)
                  << ",\"start\":" << (r.allocated ? r.allocation.startHour : 0) << ",\"end\":" << (r.allocated ? r.allocation.endHour : 0)
                  << ",\"method\":" << jsonText(r.method.profile.method) << ",\"runtime\":" << r.method.runtimeHours << "}";
    }
    std::cout << "],\"sources\":[";
    for (std::size_t i = 0; i < p.resources.sources.size(); ++i) {
        std::cout << (i ? "," : "") << "{\"id\":" << p.resources.sources[i].source.id << ",\"remaining\":" << p.resources.sources[i].remainingWaterLitres << "}";
    }
    std::cout << "],\"summary\":{\"demand\":" << p.water.totalLitres << ",\"allocated\":" << allocatedLitres << "}}\n";
}

void exportCsv(const PipelineResult& p) {
    std::ofstream out("daily_irrigation_report.csv");
    if (!out) throw std::runtime_error("Cannot create daily_irrigation_report.csv");
    out << "rank,field_id,field_name,crop,soil,moisture_status,moisture_percent,rainfall_mm,max_temperature_c,water_litres,priority_score,method,source_id,start_time,end_time\n";
    for (const auto& r : p.rows) {
        out << r.rank << ',' << r.field.id << ',' << r.field.name << ',' << r.field.cropName << ',' << r.field.soilType << ','
            << statusText(r.moisture.status) << ',' << r.moisture.reading.moisturePercent << ',' << r.weather.forecast.expectedRainfallMm << ','
            << r.weather.forecast.maximumTemperatureC << ',' << r.water.recommendedWaterLitres << ',' << r.priorityScore << ','
            << r.method.profile.method << ',' << (r.allocated ? r.allocation.sourceId : 0) << ','
            << (r.allocated ? timeLabel(r.allocation.startHour) : "") << ',' << (r.allocated ? timeLabel(r.allocation.endHour) : "") << '\n';
    }
    std::cout << "Exported daily_irrigation_report.csv\n";
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        const std::string mode = argc > 1 ? argv[1] : "";
        const PipelineResult p = runPipeline();
        if (mode == "--json") {
            printJson(p);
            return 0;
        }
        if (mode == "--phase") {
            const int phase = argc > 2 ? std::stoi(argv[2]) : 0;
            if (phase < 1 || phase > 9) throw std::runtime_error("Use --phase 1 to --phase 9");
            std::cout << "Running phases 1-" << phase << " (each feeds the next)\n";
            if (phase == 9) printDashboard(p); else printPhase(phase, p);
            return 0;
        }
        std::cout << "SMART CROP-BASED IRRIGATION SYSTEM: connected pipeline (phases 1 -> 9)\n";
        for (int phase = 1; phase <= 8; ++phase) printPhase(phase, p);
        printDashboard(p);
        if (mode == "--export-report") exportCsv(p);
    } catch (const std::exception& error) {
        std::cerr << "Pipeline error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
