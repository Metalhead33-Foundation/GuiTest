#include "WasmDelegate.hpp"

#include <WasmBase/WasmMemory.hpp>
#include <WasmBase/WasmVMContext.hpp>

#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace Mh::Scripting::Wasm {

namespace {

std::size_t slotWidthFor(WASM::ValueTypeCode code) noexcept
{
	switch (code) {
	case WASM::ValueTypeCode::V128:
		return 16u;
	case WASM::ValueTypeCode::I32:
	case WASM::ValueTypeCode::S32:
	case WASM::ValueTypeCode::I8:
	case WASM::ValueTypeCode::I16:
	case WASM::ValueTypeCode::F32:
		return 4u;
	default:
		return 8u;
	}
}

std::size_t slotStrideFor(WASM::ValueTypeCode code) noexcept
{
	return code == WASM::ValueTypeCode::V128 ? 16u : 8u;
}

void writeArgSlot(std::uint8_t* slot, WASM::ValueTypeCode kind, const WASM::Value& val) noexcept
{
	std::memset(slot, 0, 16u);
	switch (kind) {
	case WASM::ValueTypeCode::I32:
	case WASM::ValueTypeCode::S32:
	case WASM::ValueTypeCode::I8:
	case WASM::ValueTypeCode::I16: {
		std::int32_t v = val.i32;
		std::memcpy(slot, &v, sizeof(v));
		break;
	}
	case WASM::ValueTypeCode::I64:
	case WASM::ValueTypeCode::S64: {
		std::int64_t v = val.i64;
		std::memcpy(slot, &v, sizeof(v));
		break;
	}
	case WASM::ValueTypeCode::F32: {
		float v = val.f32;
		std::memcpy(slot, &v, sizeof(v));
		break;
	}
	case WASM::ValueTypeCode::F64: {
		double v = val.f64;
		std::memcpy(slot, &v, sizeof(v));
		break;
	}
	case WASM::ValueTypeCode::V128:
		std::memcpy(slot, val.v128, 16u);
		break;
	default: {
		void* ref = val.ref;
		std::memcpy(slot, &ref, sizeof(ref));
		break;
	}
	}
}

WASM::Value readResultSlot(const std::uint8_t* slot, WASM::ValueTypeCode kind) noexcept
{
	WASM::Value out{};
	out.kind = kind;
	switch (kind) {
	case WASM::ValueTypeCode::I32:
	case WASM::ValueTypeCode::S32:
	case WASM::ValueTypeCode::I8:
	case WASM::ValueTypeCode::I16:
		std::memcpy(&out.i32, slot, sizeof(out.i32));
		break;
	case WASM::ValueTypeCode::I64:
	case WASM::ValueTypeCode::S64:
		std::memcpy(&out.i64, slot, sizeof(out.i64));
		break;
	case WASM::ValueTypeCode::F32:
		std::memcpy(&out.f32, slot, sizeof(out.f32));
		break;
	case WASM::ValueTypeCode::F64:
		std::memcpy(&out.f64, slot, sizeof(out.f64));
		break;
	case WASM::ValueTypeCode::V128:
		std::memcpy(out.v128, slot, 16u);
		break;
	default:
		std::memcpy(&out.ref, slot, sizeof(out.ref));
		break;
	}
	return out;
}

bool checkMemoryRange(const WASM::LinearMemory* mem, std::uint32_t ptr, std::uint32_t len) noexcept
{
	if (mem == nullptr) {
		return false;
	}
	const std::uint64_t memSize = WASM::wasm_memory_size(mem);
	const std::uint64_t up = static_cast<std::uint64_t>(ptr);
	const std::uint64_t ul = static_cast<std::uint64_t>(len);
	if (up > memSize || ul > memSize - up) {
		return false;
	}
	if (ul > 0u && mem->memoryBase == nullptr) {
		return false;
	}
	return true;
}

} // namespace

Delegate::Delegate(WASM::ModuleInstance& instance, DelegateOptions options)
	: instance_(&instance)
	, cache_(std::make_unique<WASM::ModuleCallCache>(instance))
	, options_(std::move(options))
{
}

Delegate::~Delegate() noexcept
{
	release();
}

Delegate::Delegate(Delegate&& other) noexcept
	: instance_(std::exchange(other.instance_, nullptr))
	, cache_(std::move(other.cache_))
	, options_(std::move(other.options_))
{
}

Delegate& Delegate::operator=(Delegate&& other) noexcept
{
	if (this != &other) {
		release();
		instance_ = std::exchange(other.instance_, nullptr);
		cache_ = std::move(other.cache_);
		options_ = std::move(other.options_);
	}
	return *this;
}

void Delegate::release() noexcept
{
	if (alive() && options_.invokeDisposeOnRelease && !options_.disposeMethod.empty()) {
		try {
			(void)tryCallVoid(options_.disposeMethod);
		} catch (...) {
			// Teardown must remain noexcept even if the guest traps during disposal.
		}
	}
	cache_.reset();
	instance_ = nullptr;
}

std::string Delegate::resolveExportName(std::string_view methodName) const
{
	std::string out;
	out.reserve(options_.prefix.size() + methodName.size());
	out.append(options_.prefix);
	out.append(methodName);
	return out;
}

std::size_t Delegate::selfArgCount() const noexcept
{
	return std::holds_alternative<std::monostate>(options_.selfHandle) ? 0u : 1u;
}

bool Delegate::hasRawExport(std::string_view rawExportName) const noexcept
{
	return alive() && cache_->find(rawExportName) != nullptr;
}

bool Delegate::hasMethod(std::string_view methodName) const noexcept
{
	if (!alive()) {
		return false;
	}
	const WASM::ModuleFfiEntry* entry = cache_->find(resolveExportName(methodName));
	return entry != nullptr && entry->paramCount >= selfArgCount();
}

std::optional<std::size_t> Delegate::methodParamCount(std::string_view methodName) const noexcept
{
	if (!alive()) {
		return std::nullopt;
	}
	const WASM::ModuleFfiEntry* entry = cache_->find(resolveExportName(methodName));
	const std::size_t selfCount = selfArgCount();
	if (entry == nullptr || entry->paramCount < selfCount) {
		return std::nullopt;
	}
	return entry->paramCount - selfCount;
}

bool Delegate::invokeRawExport(std::string_view rawExportName,
							   std::span<const WASM::Value> args,
							   std::vector<WASM::Value>* results,
							   bool* found) const
{
	if (!alive()) {
		if (found != nullptr) *found = false;
		return false;
	}
	const WASM::ModuleFfiEntry* entry = cache_->find(rawExportName);
	if (entry == nullptr) {
		if (found != nullptr) *found = false;
		return false;
	}
	if (found != nullptr) *found = true;

	if (entry->paramCount != args.size()) {
		throw std::runtime_error("wasm delegate: export '" + std::string(rawExportName)
			+ "' expects " + std::to_string(entry->paramCount)
			+ " argument(s), got " + std::to_string(args.size()));
	}

	// Stage every argument in its own 16-byte aligned slot so libffi reads exact widths.
	struct alignas(16) Slot {
		std::uint8_t bytes[16];
	};
	std::vector<Slot> argSlots(entry->paramCount);
	std::vector<void*> argPtrs(entry->paramCount, nullptr);
	for (std::size_t i = 0; i < entry->paramCount; ++i) {
		writeArgSlot(argSlots[i].bytes, entry->paramKinds[i], args[i]);
		argPtrs[i] = argSlots[i].bytes;
	}

	if (entry->resultCount == 0u) {
		cache_->call(*entry, nullptr, argPtrs.data());
		WASM::checkTrap();
		if (results != nullptr) results->clear();
		return true;
	}

	if (entry->resultCount == 1u && !entry->multiResult) {
		Slot resultSlot{};
		cache_->call(*entry, resultSlot.bytes, argPtrs.data());
		WASM::checkTrap();
		if (results != nullptr) {
			results->clear();
			results->push_back(readResultSlot(resultSlot.bytes, entry->resultKind));
		}
		return true;
	}

	// Multi-result layout matches ModuleCallCache: 16-byte stride for v128, 8-byte for scalars.
	std::size_t totalBytes = 0u;
	std::vector<std::size_t> offsets;
	offsets.reserve(entry->resultCount);
	for (const WASM::ValueTypeCode kind : entry->resultKinds) {
		offsets.push_back(totalBytes);
		totalBytes += slotStrideFor(kind);
	}
	const std::size_t slotCount = (totalBytes + sizeof(Slot) - 1u) / sizeof(Slot);
	std::vector<Slot> resultBuffer(std::max<std::size_t>(slotCount, 1u));
	auto* rawBase = reinterpret_cast<std::uint8_t*>(resultBuffer.data());

	cache_->call(*entry, rawBase, argPtrs.data());
	WASM::checkTrap();

	if (results != nullptr) {
		results->clear();
		results->reserve(entry->resultCount);
		for (std::size_t i = 0; i < entry->resultCount; ++i) {
			(void)slotWidthFor(entry->resultKinds[i]);
			results->push_back(readResultSlot(rawBase + offsets[i], entry->resultKinds[i]));
		}
	}
	return true;
}

bool Delegate::callValues(std::string_view methodName,
						  std::span<const WASM::Value> args,
						  std::vector<WASM::Value>* results,
						  bool* found) const
{
	if (!alive()) {
		if (found != nullptr) *found = false;
		return false;
	}
	const std::string fullName = resolveExportName(methodName);
	if (std::holds_alternative<std::monostate>(options_.selfHandle)) {
		return invokeRawExport(fullName, args, results, found);
	}
	std::vector<WASM::Value> withSelf;
	withSelf.reserve(1u + args.size());
	if (const auto* s32 = std::get_if<std::int32_t>(&options_.selfHandle)) {
		withSelf.push_back(Detail::toWasmValue(*s32));
	} else if (const auto* s64 = std::get_if<std::int64_t>(&options_.selfHandle)) {
		withSelf.push_back(Detail::toWasmValue(*s64));
	}
	for (const WASM::Value& arg : args) {
		withSelf.push_back(arg);
	}
	return invokeRawExport(fullName, withSelf, results, found);
}

bool Delegate::readGlobal(std::string_view name, WASM::Value& out) const noexcept
{
	if (!alive()) {
		return false;
	}
	try {
		const std::string fullName = resolveExportName(name);
		const auto global = instance_->exportedGlobal(fullName);
		if (!global.has_value() || *global == nullptr) {
			return false;
		}
		out = **global;
		return true;
	} catch (...) {
		return false;
	}
}

bool Delegate::writeGlobal(std::string_view name, const WASM::Value& value) const noexcept
{
	if (!alive()) {
		return false;
	}
	try {
		const std::string fullName = resolveExportName(name);
		const auto type = instance_->exportedGlobalType(fullName);
		if (!type.has_value() || !type->isMutable) {
			return false;
		}
		const auto global = instance_->exportedGlobal(fullName);
		if (!global.has_value() || *global == nullptr) {
			return false;
		}
		**global = value;
		return true;
	} catch (...) {
		return false;
	}
}

WASM::LinearMemory* Delegate::memory() const noexcept
{
	if (!alive()) {
		return nullptr;
	}
	try {
		if (!options_.memoryExportName.empty()) {
			if (const auto mem = instance_->exportedMemory(options_.memoryExportName);
				mem.has_value() && *mem != nullptr) {
				return *mem;
			}
		}
		WASM::VMContext* ctx = instance_->context();
		if (ctx != nullptr && ctx->memoryCount > 0u && ctx->memories != nullptr) {
			return ctx->memories[0];
		}
	} catch (...) {
		return nullptr;
	}
	return nullptr;
}

std::optional<std::vector<std::byte>> Delegate::readBytes(std::uint32_t ptr,
														  std::uint32_t len) const
{
	WASM::LinearMemory* mem = memory();
	if (!checkMemoryRange(mem, ptr, len)) {
		return std::nullopt;
	}
	std::vector<std::byte> out(len);
	if (len > 0u) {
		std::memcpy(out.data(), mem->memoryBase + ptr, len);
	}
	return out;
}

std::optional<std::string> Delegate::readUtf8(std::uint32_t ptr, std::uint32_t len) const
{
	WASM::LinearMemory* mem = memory();
	if (!checkMemoryRange(mem, ptr, len)) {
		return std::nullopt;
	}
	if (len == 0u) {
		return std::string{};
	}
	return std::string(reinterpret_cast<const char*>(mem->memoryBase + ptr), len);
}

std::optional<std::string> Delegate::readPackedUtf8(std::uint64_t packedSlice) const
{
	if (packedSlice == 0u) {
		return std::nullopt;
	}
	const DelegateSlice slice = DelegateSlice::unpack(packedSlice);
	return readUtf8(slice.ptr, slice.len);
}

bool Delegate::writeBytes(std::uint32_t ptr, std::span<const std::byte> data) const noexcept
{
	if (data.size() > static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
		return false;
	}
	const std::uint32_t len = static_cast<std::uint32_t>(data.size());
	WASM::LinearMemory* mem = memory();
	if (!checkMemoryRange(mem, ptr, len)) {
		return false;
	}
	if (len > 0u) {
		std::memcpy(mem->memoryBase + ptr, data.data(), len);
	}
	return true;
}

bool Delegate::writeUtf8(std::uint32_t ptr,
						 std::uint32_t capacity,
						 std::string_view text,
						 std::uint32_t* writtenOut) const noexcept
{
	if (text.size() > static_cast<std::size_t>(capacity)) {
		return false;
	}
	const std::uint32_t len = static_cast<std::uint32_t>(text.size());
	WASM::LinearMemory* mem = memory();
	if (!checkMemoryRange(mem, ptr, len)) {
		return false;
	}
	if (len > 0u) {
		std::memcpy(mem->memoryBase + ptr, text.data(), len);
	}
	if (writtenOut != nullptr) {
		*writtenOut = len;
	}
	return true;
}

std::optional<std::uint32_t> Delegate::allocGuestBuffer(std::uint32_t size) const
{
	if (!alive() || options_.allocMethod.empty()) {
		return std::nullopt;
	}
	const WASM::ModuleFfiEntry* entry = cache_->find(options_.allocMethod);
	if (entry == nullptr) {
		return std::nullopt;
	}
	std::vector<WASM::Value> args;
	if (!std::holds_alternative<std::monostate>(options_.selfHandle) && entry->paramCount == 2u) {
		if (const auto* s32 = std::get_if<std::int32_t>(&options_.selfHandle)) {
			args.push_back(Detail::toWasmValue(*s32));
		} else if (const auto* s64 = std::get_if<std::int64_t>(&options_.selfHandle)) {
			args.push_back(Detail::toWasmValue(*s64));
		}
		args.push_back(Detail::toWasmValue(static_cast<std::int32_t>(size)));
	} else if (entry->paramCount == 1u) {
		args.push_back(Detail::toWasmValue(static_cast<std::int32_t>(size)));
	} else {
		return std::nullopt;
	}

	std::vector<WASM::Value> results;
	bool found = false;
	if (!invokeRawExport(options_.allocMethod, args, &results, &found) || !found
		|| results.size() != 1u) {
		return std::nullopt;
	}
	const std::uint32_t ptr = static_cast<std::uint32_t>(results.front().i32);
	if (ptr == 0u && size > 0u) {
		return std::nullopt;
	}
	return ptr;
}

void Delegate::freeGuestBuffer(std::uint32_t ptr, std::uint32_t size) const noexcept
{
	if (!alive() || options_.freeMethod.empty() || ptr == 0u) {
		return;
	}
	try {
		const WASM::ModuleFfiEntry* entry = cache_->find(options_.freeMethod);
		if (entry == nullptr) {
			return;
		}
		const bool hasSelf = !std::holds_alternative<std::monostate>(options_.selfHandle);
		std::vector<WASM::Value> args;
		if (hasSelf && entry->paramCount == 3u) {
			if (const auto* s32 = std::get_if<std::int32_t>(&options_.selfHandle)) {
				args.push_back(Detail::toWasmValue(*s32));
			} else if (const auto* s64 = std::get_if<std::int64_t>(&options_.selfHandle)) {
				args.push_back(Detail::toWasmValue(*s64));
			}
			args.push_back(Detail::toWasmValue(static_cast<std::int32_t>(ptr)));
			args.push_back(Detail::toWasmValue(static_cast<std::int32_t>(size)));
		} else if (entry->paramCount == 2u) {
			args.push_back(Detail::toWasmValue(static_cast<std::int32_t>(ptr)));
			args.push_back(Detail::toWasmValue(static_cast<std::int32_t>(size)));
		} else if (entry->paramCount == 1u) {
			args.push_back(Detail::toWasmValue(static_cast<std::int32_t>(ptr)));
		} else {
			return;
		}
		(void)invokeRawExport(options_.freeMethod, args, nullptr, nullptr);
	} catch (...) {
		// Guest deallocation failure must never unwind out of a ScopeGuard.
	}
}

ComponentDelegate::ComponentDelegate(WASM::ComponentInstanceHandle& instance,
									 std::string prefix)
	: instance_(&instance)
	, cache_(std::make_unique<WASM::ComponentCallCache>(instance))
	, prefix_(std::move(prefix))
{
}

ComponentDelegate::~ComponentDelegate() noexcept
{
	release();
}

ComponentDelegate::ComponentDelegate(ComponentDelegate&& other) noexcept
	: instance_(std::exchange(other.instance_, nullptr))
	, cache_(std::move(other.cache_))
	, prefix_(std::move(other.prefix_))
{
}

ComponentDelegate& ComponentDelegate::operator=(ComponentDelegate&& other) noexcept
{
	if (this != &other) {
		release();
		instance_ = std::exchange(other.instance_, nullptr);
		cache_ = std::move(other.cache_);
		prefix_ = std::move(other.prefix_);
	}
	return *this;
}

void ComponentDelegate::release() noexcept
{
	cache_.reset();
	instance_ = nullptr;
}

std::string ComponentDelegate::resolveExportName(std::string_view methodName) const
{
	std::string out;
	out.reserve(prefix_.size() + methodName.size());
	out.append(prefix_);
	out.append(methodName);
	return out;
}

bool ComponentDelegate::hasMethod(std::string_view methodName) const noexcept
{
	return alive() && cache_->find(resolveExportName(methodName)) != nullptr;
}

bool ComponentDelegate::callValues(std::string_view methodName,
								   std::span<const WASM::Value> args,
								   std::vector<WASM::Value>* results,
								   bool* found) const
{
	if (!alive()) {
		if (found != nullptr) *found = false;
		return false;
	}
	const std::string fullName = resolveExportName(methodName);
	const WASM::ComponentFfiEntry* entry = cache_->find(fullName);
	if (entry == nullptr) {
		if (found != nullptr) *found = false;
		return false;
	}
	if (found != nullptr) *found = true;

	std::vector<WASM::Value> out = cache_->call(*entry, args);
	if (results != nullptr) {
		*results = std::move(out);
	}
	return true;
}

} // namespace Mh::Scripting::Wasm
