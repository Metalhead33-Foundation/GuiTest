#ifndef MH_SCRIPTING_PYTHON_PYTHONCOMPAT_HPP
#define MH_SCRIPTING_PYTHON_PYTHONCOMPAT_HPP
/**
 * @file PythonCompat.hpp
 * @brief Warning-clean CPython 3.x embedding C API header wrapper.
 */
#ifndef PY_SSIZE_T_CLEAN
#define PY_SSIZE_T_CLEAN
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif

#include <Python.h>

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#endif // MH_SCRIPTING_PYTHON_PYTHONCOMPAT_HPP
