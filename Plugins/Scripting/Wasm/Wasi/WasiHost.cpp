#include <Scripting/Wasm/Wasi/WasiHost.hpp>

namespace Mh::Scripting::Wasm {

WasiHost::WasiHost(WasiConfig config)
	: core_(std::move(config))
	, preview1_(core_)
	, preview2_(core_)
	, preview3_(core_)
{
}

WasiHost::~WasiHost() = default;

void WasiHost::attachPreview1(WASM::RegistryImportResolver& resolver)
{
	registerWasiPreview1(resolver);
}

void WasiHost::attachPreview2(WASM::Store& store, WASM::ComponentHostImports& imports)
{
	preview2_.attach(store, imports);
}

void WasiHost::attachPreview3(WASM::Store& store, WASM::ComponentHostImports& imports,
							  WASM::ComponentInstanceHandle* asyncHandle)
{
	preview3_.attach(store, imports, asyncHandle);
}

void WasiHost::attachAllComponents(WASM::Store& store, WASM::ComponentHostImports& imports,
								   WASM::ComponentInstanceHandle* asyncHandle)
{
	preview2_.attach(store, imports);
	preview3_.attach(store, imports, asyncHandle);
}

} // namespace Mh::Scripting::Wasm
