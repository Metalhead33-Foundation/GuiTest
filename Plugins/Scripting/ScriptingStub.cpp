#include "ScriptingLib.hpp"

namespace Mh::Scripting {

const char* scriptingPluginVersion() noexcept
{
#ifdef MH_SCRIPTING_HAS_QUICKJS
	return "0.1.0-quickjs";
#else
	return "0.1.0-no-quickjs";
#endif
}

bool scriptingHasQuickJs() noexcept
{
#ifdef MH_SCRIPTING_HAS_QUICKJS
	return true;
#else
	return false;
#endif
}

} // namespace Mh::Scripting
