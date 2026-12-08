INCLUDEPATH += $$quote($$PWD/..)
# Use a relative path from the root of the build tree
SEPHA_BUILD_DIR = $$shadowed($$PWD)
LIBS += -L$$SEPHA_BUILD_DIR -lSepha
