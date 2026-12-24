TEMPLATE = app
TARGET = VoiceAnalyser
CONFIG += console c++2a link_pkgconfig
CONFIG -= qt

# The voice analyser (docs/ASSET_PIPELINE.md section 2.4): a voice line to a `.lvis` viseme
# track through the amplitude path. A build-time tool like Tools/ShaderGen and
# Tools/AssetConverter: the engine links none of it and ships none of it; it links Lotte for the
# record types (`writeVisemeTrack`) and Euphemy for the decode (libsndfile).
include($$PWD/../../Lib/Lotte/Lotte.pri)

SOURCES += \
    main.cpp \
    VoiceAnalysis.cpp

HEADERS += \
    VoiceAnalysis.hpp

DISTFILES += README.md
