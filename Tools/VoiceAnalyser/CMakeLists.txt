find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    pkg_check_modules(NLOHMANN_JSON REQUIRED IMPORTED_TARGET nlohmann_json)
endif()

add_executable(VoiceAnalyser
    main.cpp
    VoiceAnalysis.cpp
)
mh_apply_common_flags(VoiceAnalyser)
target_include_directories(VoiceAnalyser PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(VoiceAnalyser PRIVATE MhLib::Lotte)
if(TARGET nlohmann_json::nlohmann_json)
    target_link_libraries(VoiceAnalyser PRIVATE nlohmann_json::nlohmann_json)
else()
    target_link_libraries(VoiceAnalyser PRIVATE PkgConfig::NLOHMANN_JSON)
endif()

mh_install_executable(VoiceAnalyser)
