#include "ScriptingLib.hpp"

namespace Mh::Scripting {

const char* scriptingPluginVersion() noexcept
{
#if defined(MH_SCRIPTING_BUILD_HAS_QUICKJS) || defined(MH_SCRIPTING_HAS_QUICKJS)
	return "0.1.0-quickjs";
#else
	return "0.1.0-no-quickjs";
#endif
}

bool scriptingHasQuickJs() noexcept
{
#if defined(MH_SCRIPTING_BUILD_HAS_QUICKJS) || defined(MH_SCRIPTING_HAS_QUICKJS)
	return true;
#else
	return false;
#endif
}

bool scriptingHasLua() noexcept
{
#if defined(MH_SCRIPTING_BUILD_HAS_LUA) || defined(MH_SCRIPTING_HAS_LUA)
	return true;
#else
	return false;
#endif
}

bool scriptingHasRuby() noexcept
{
#if defined(MH_SCRIPTING_BUILD_HAS_RUBY) || defined(MH_SCRIPTING_HAS_RUBY)
	return true;
#else
	return false;
#endif
}

bool scriptingHasPython() noexcept
{
#if defined(MH_SCRIPTING_BUILD_HAS_PYTHON) || defined(MH_SCRIPTING_HAS_PYTHON)
	return true;
#else
	return false;
#endif
}

} // namespace Mh::Scripting
