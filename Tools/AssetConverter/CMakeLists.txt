find_package(assimp CONFIG REQUIRED)

add_executable(AssetConverter
    main.cpp
    AssetConvert.cpp
    GltfWrite.cpp
    AssimpExport.cpp
    RecordConvert.cpp
)
mh_apply_common_flags(AssetConverter)
target_include_directories(AssetConverter PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(AssetConverter PRIVATE
    MhLib::Gltf
    MhLib::Assimp
    MhLib::Lotte
    assimp::assimp
)

mh_install_executable(AssetConverter)
