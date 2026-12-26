# Consumer-side include for the Scripting middleware plugin stub: puts `Plugins/` on
# the include path so `<Scripting/ScriptingLib.hpp>` resolves, links `libMhScripting`
# from the build tree, and pulls Elvavena in with `Elvavena.pri`.
INCLUDEPATH += $$quote($$PWD/..)
SCRIPTING_BUILD_DIR = $$shadowed($$PWD)
LIBS += -L$$SCRIPTING_BUILD_DIR -lMhScripting
include($$PWD/../../Lib/Elvavena/Elvavena.pri)
