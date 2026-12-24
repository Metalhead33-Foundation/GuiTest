TEMPLATE = app
TARGET = AssetPacker
CONFIG += console c++2a
CONFIG -= qt

# The packer half of `docs/ASSET_STREAMING.md` §4: a directory, `.zip` or `.tar` into one
# `.epak` archive. Like every tool in `Tools/` it is a *build-time* program - the engine links
# none of it - and it links Euphemy for the container writer (`EuphPackageArchive.hpp`, hence
# libzstd) and zlib for the zip's raw deflate streams.
include($$PWD/../../Lib/Euphemy/Euphemy.pri)
include($$PWD/../../Lib/Elvavena/Elvavena.pri)

LIBS += -lz -lzstd -lcrypto

SOURCES += \
    main.cpp \
    InputSources.cpp

HEADERS += \
    InputSources.hpp

DISTFILES += README.md
