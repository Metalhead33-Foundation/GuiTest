# Optional QuickJS detection shared by `Scripting.pro` and consumer-side `Scripting.pri`.
#
# When `QUICKJS_PREFIX` is unset, prefer `quickjs-ng` from `pkg-config` because it ships
# a position-independent shared library (`libqjs.so`) safe to link into `libMhScripting.so`.
# Otherwise fall back to a Bellard QuickJS prefix (`/usr/local` by default).
MH_SCRIPTING_QUICKJS_FOUND =

isEmpty(QUICKJS_PREFIX) {
    system(pkg-config --exists quickjs-ng) {
        CONFIG += link_pkgconfig
        PKGCONFIG += quickjs-ng
        DEFINES += MH_SCRIPTING_HAS_QUICKJS MH_SCRIPTING_QUICKJS_NG
        MH_SCRIPTING_QUICKJS_FOUND = 1
    } else {
        QUICKJS_PREFIX = /usr/local
    }
}

isEmpty(MH_SCRIPTING_QUICKJS_FOUND) {
    exists($$QUICKJS_PREFIX/include/quickjs/quickjs.h) {
        DEFINES += MH_SCRIPTING_HAS_QUICKJS
        QMAKE_CXXFLAGS += -isystem $$QUICKJS_PREFIX/include/quickjs
        LIBS += -L$$QUICKJS_PREFIX/lib/quickjs -lquickjs -lm -ldl -lpthread
        MH_SCRIPTING_QUICKJS_FOUND = 1
    }
}
