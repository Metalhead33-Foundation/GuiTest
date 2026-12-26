find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Zstd REQUIRED)

add_executable(AssetPacker
    main.cpp
    InputSources.cpp
)
mh_apply_common_flags(AssetPacker)
target_include_directories(AssetPacker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(AssetPacker PRIVATE
    MhLib::Euphemy
    MhLib::Elvavena
    ZLIB::ZLIB
    Zstd::Zstd
    OpenSSL::Crypto
)

mh_install_executable(AssetPacker)
