TEMPLATE = app
TARGET = ScriptingGen
CONFIG += console c++2a link_pkgconfig
CONFIG -= qt

# Offline `mh.scripting/1` descriptor-driven binding generator (`Tools/ScriptingGen/README.md`).
# Parses JSON into a typed IR at the tool boundary only — no engine library links nlohmann_json.
PKGCONFIG += nlohmann_json

SOURCES += \
    main.cpp \
    DescriptorIr.cpp \
    EmitQuickJs.cpp \
    EmitTypeScript.cpp \
    EmitWasmJit.cpp \
    EmitConformanceTests.cpp

HEADERS += \
    DescriptorIr.hpp \
    EmitQuickJs.hpp \
    EmitTypeScript.hpp \
    EmitWasmJit.hpp \
    EmitConformanceTests.hpp

DISTFILES += \
    README.md \
    examples/sample_widget.json
