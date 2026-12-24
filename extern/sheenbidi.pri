# Vendored SheenBidi: the Unicode Bidirectional Algorithm (UAX#9).
#
# `extern/SheenBidi` is a submodule of <https://github.com/Tehreer/SheenBidi>.
# Lotte compiles the library's single-translation-unit build directly into the
# library (`Source/SheenBidi.c` with `SB_CONFIG_UNITY`), so no separate archive
# or host package is needed. The public headers live in `Headers/` and are
# included as `<SheenBidi/SheenBidi.h>`; the unity source also needs `Source/`
# on the include path for its internal `#include <API/...>` directives.
#
# Include this from every project that compiles or calls the bidi code. Lotte's
# `LteBidi.cpp` is the only consumer; units that merely link `libLotte` do not
# need the include path or the compiler define.

SHEENBIDI_ROOT = $$PWD/SheenBidi
INCLUDEPATH += $$SHEENBIDI_ROOT/Headers $$SHEENBIDI_ROOT/Source
DEFINES += SB_CONFIG_UNITY
SOURCES += $$SHEENBIDI_ROOT/Source/SheenBidi.c
