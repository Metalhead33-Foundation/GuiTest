INCLUDEPATH += $$quote($$PWD/..)
# Use a relative path from the root of the build tree
SEPHA_BUILD_DIR = $$shadowed($$PWD)
ELVAVENA_BUILD_DIR = $$shadowed($$PWD/../Elvavena)
EUPHEMY_BUILD_DIR = $$shadowed($$PWD/../Euphemy)
LIBS += -L$$SEPHA_BUILD_DIR -lSepha
LIBS += -L$$EUPHEMY_BUILD_DIR -lEuphemy
LIBS += -L$$ELVAVENA_BUILD_DIR -lElvavena
