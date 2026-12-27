# An out-of-tree MhLib consumer (QMake flavour) - and the starting point of a game repository.
#
#   mkdir -p build && cd build
#   /usr/bin/qmake6 ../consumer.pro MHLIB_PRI=/path/to/mhlib-prefix/lib64/qmake/MhLib.pri
#   env MAKE=/usr/bin/make /usr/bin/make -j16
#   ./MhLibConsumer
TEMPLATE = app
TARGET = MhLibConsumer
CONFIG += console c++2a
CONFIG -= qt app_bundle

SOURCES += main.cpp

isEmpty(MHLIB_PRI): error("Pass MHLIB_PRI=<mhlib-prefix>/<libdir>/qmake/MhLib.pri to qmake")
!exists($$MHLIB_PRI): error("MHLIB_PRI does not exist: $$MHLIB_PRI")

# Libraries to link; Euphemy and Elvavena are added automatically.
MHLIB_MODULES = Lotte
# Copy every engine shared object (including the dlopen-ed backends) beside the binary.
CONFIG += mhlib_deploy
include($$MHLIB_PRI)
