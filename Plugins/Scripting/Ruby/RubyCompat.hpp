#ifndef MH_SCRIPTING_RUBY_RUBYCOMPAT_HPP
#define MH_SCRIPTING_RUBY_RUBYCOMPAT_HPP
/**
 * @file RubyCompat.hpp
 * @brief Warning-clean CRuby C API header wrapper for C++20 consumers.
 *
 * @note `MhScriptingRuby` uses the system CRuby C API (`libruby`) so no vendoring is
 *       required. If per-VM isolation without CRuby's process-global VM is needed,
 *       `mruby` can be vendored as a separate drop-in backend plugin.
 */
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#if defined(__clang__)
#pragma GCC diagnostic ignored "-Wdeprecated-register"
#else
#pragma GCC diagnostic ignored "-Wregister"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#endif

#include <ruby.h>

// CRuby's headers redefine snprintf/vsnprintf as macros, which breaks std::snprintf in C++.
#ifdef snprintf
#undef snprintf
#endif
#ifdef vsnprintf
#undef vsnprintf
#endif

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

#endif // MH_SCRIPTING_RUBY_RUBYCOMPAT_HPP
