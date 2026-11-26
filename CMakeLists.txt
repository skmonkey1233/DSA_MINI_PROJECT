cmake_minimum_required(VERSION 3.16)
project(smart_crop_irrigation LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(phase1_dataset src/phase1_dataset.cpp)
target_include_directories(phase1_dataset PRIVATE include)

add_executable(phase2_field_management src/phase2_field_management.cpp)
target_include_directories(phase2_field_management PRIVATE include)

add_executable(phase3_moisture_monitoring src/phase3_moisture_monitoring.cpp)
target_include_directories(phase3_moisture_monitoring PRIVATE include)

add_executable(phase4_weather_advisory src/phase4_weather_advisory.cpp)
target_include_directories(phase4_weather_advisory PRIVATE include)

add_executable(phase5_water_calculation src/phase5_water_calculation.cpp)
target_include_directories(phase5_water_calculation PRIVATE include)

add_executable(phase6_irrigation_scheduler src/phase6_irrigation_scheduler.cpp)
target_include_directories(phase6_irrigation_scheduler PRIVATE include)

add_executable(phase7_resource_management src/phase7_resource_management.cpp)
target_include_directories(phase7_resource_management PRIVATE include)

add_executable(phase8_method_recommendations src/phase8_method_recommendations.cpp)
target_include_directories(phase8_method_recommendations PRIVATE include)

add_executable(phase9_dashboard src/phase9_dashboard.cpp)
target_include_directories(phase9_dashboard PRIVATE include)

include(CTest)
if(BUILD_TESTING)
    add_executable(phase10_system_tests tests/phase10_system_tests.cpp)
    add_test(NAME phase10_system_tests COMMAND phase10_system_tests)
endif()

if(BUILD_TESTING)
    add_executable(pipeline_tests tests/pipeline_tests.cpp)
    target_include_directories(pipeline_tests PRIVATE include)
    add_test(NAME pipeline_tests COMMAND pipeline_tests WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
endif()
