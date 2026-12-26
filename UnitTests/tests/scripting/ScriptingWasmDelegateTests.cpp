#include <catch2/catch_test_macros.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Scripting/Wasm/WasmDelegate.hpp>
#include <Scripting/Wasm/WasmItemModel.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmRuntime.hpp>
#include <WasmBase/WasmTrap.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ByteVec = std::vector<std::uint8_t>;

void encodeUleb128(ByteVec& out, std::uint32_t value)
{
	do {
		std::uint8_t byte = static_cast<std::uint8_t>(value & 0x7Fu);
		value >>= 7;
		if (value != 0u) {
			byte |= 0x80u;
		}
		out.push_back(byte);
	} while (value != 0u);
}

void encodeSleb128(ByteVec& out, std::int64_t value)
{
	bool more = true;
	while (more) {
		std::uint8_t byte = static_cast<std::uint8_t>(value & 0x7F);
		value >>= 7;
		if ((value == 0 && (byte & 0x40u) == 0u) || (value == -1 && (byte & 0x40u) != 0u)) {
			more = false;
		} else {
			byte |= 0x80u;
		}
		out.push_back(byte);
	}
}

void encodeName(ByteVec& out, std::string_view name)
{
	encodeUleb128(out, static_cast<std::uint32_t>(name.size()));
	for (char c : name) {
		out.push_back(static_cast<std::uint8_t>(c));
	}
}

void encodeBytes(ByteVec& out, const ByteVec& bytes)
{
	for (std::uint8_t b : bytes) {
		out.push_back(b);
	}
}

void emitSection(Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device>& ds,
				 std::uint8_t id,
				 const ByteVec& payload)
{
	ds << id;
	ByteVec sizeBuf;
	encodeUleb128(sizeBuf, static_cast<std::uint32_t>(payload.size()));
	for (std::uint8_t b : sizeBuf) {
		ds << b;
	}
	for (std::uint8_t b : payload) {
		ds << b;
	}
}

std::vector<std::byte> finishWasmBinary(Euph::Io::MemoryDevice& dev)
{
	const std::size_t n = dev.size();
	dev.seek(0, Elv::Io::SeekOrigin::SET);
	std::vector<std::byte> out(n);
	if (n > 0u) {
		dev.read(out.data(), 1u, n);
	}
	return out;
}

void emitCorePreamble(Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device>& ds)
{
	const std::uint8_t magic[8] = { 0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00 };
	for (std::uint8_t b : magic) {
		ds << b;
	}
}

void encodeFuncType(ByteVec& out, const ByteVec& params, const ByteVec& results)
{
	out.push_back(0x60u);
	encodeUleb128(out, static_cast<std::uint32_t>(params.size()));
	encodeBytes(out, params);
	encodeUleb128(out, static_cast<std::uint32_t>(results.size()));
	encodeBytes(out, results);
}

void encodeFuncBody(ByteVec& out, const ByteVec& locals, const ByteVec& expr)
{
	ByteVec body;
	encodeBytes(body, locals);
	encodeBytes(body, expr);
	body.push_back(0x0Bu); // end
	encodeUleb128(out, static_cast<std::uint32_t>(body.size()));
	encodeBytes(out, body);
}

void encodeExport(ByteVec& out, std::string_view name, std::uint8_t kind, std::uint32_t index)
{
	encodeName(out, name);
	out.push_back(kind);
	encodeUleb128(out, index);
}

void encodeGlobal(ByteVec& out, std::uint8_t valType, bool isMut, std::int32_t initVal)
{
	out.push_back(valType);
	out.push_back(isMut ? 0x01u : 0x00u);
	out.push_back(0x41u); // i32.const
	encodeSleb128(out, initVal);
	out.push_back(0x0Bu); // end
}

void encodeActiveData(ByteVec& out, std::uint32_t offset, std::string_view text)
{
	out.push_back(0x00u); // active memory 0
	out.push_back(0x41u); // i32.const
	encodeSleb128(out, static_cast<std::int64_t>(offset));
	out.push_back(0x0Bu); // end
	encodeName(out, text);
}

void encodeI64Const(ByteVec& out, std::uint64_t value)
{
	out.push_back(0x42u); // i64.const
	encodeSleb128(out, static_cast<std::int64_t>(value));
}

void encodeI32Const(ByteVec& out, std::int32_t value)
{
	out.push_back(0x41u); // i32.const
	encodeSleb128(out, value);
}

constexpr std::uint8_t kI32 = 0x7Fu;
constexpr std::uint8_t kI64 = 0x7Eu;
constexpr std::uint8_t kExportFunc = 0x00u;
constexpr std::uint8_t kExportMem = 0x02u;
constexpr std::uint8_t kExportGlobal = 0x03u;

//! Core module exercising Delegate calls, prefix, self handle, globals, memory, traps, dispose.
std::vector<std::byte> buildDelegateCoreModule()
{
	using Mh::Scripting::Wasm::DelegateSlice;

	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> ds(dev);
	emitCorePreamble(ds);

	// Types:
	// 0: (i32, i32) -> i32
	// 1: () -> i32
	// 2: () -> i64
	// 3: (i32) -> ()
	ByteVec types;
	encodeUleb128(types, 4u);
	encodeFuncType(types, { kI32, kI32 }, { kI32 });
	encodeFuncType(types, {}, { kI32 });
	encodeFuncType(types, {}, { kI64 });
	encodeFuncType(types, { kI32 }, {});
	emitSection(ds, 1, types);

	// Functions:
	// 0: add (type 0)
	// 1: trap_now (type 1)
	// 2: label (type 2)
	// 3: m_scale (type 0)
	// 4: m_dispose (type 3)
	ByteVec funcs;
	encodeUleb128(funcs, 5u);
	funcs.push_back(0u);
	funcs.push_back(1u);
	funcs.push_back(2u);
	funcs.push_back(0u);
	funcs.push_back(3u);
	emitSection(ds, 3, funcs);

	// Memory 0: min 1 page
	emitSection(ds, 5, { 0x01u, 0x00u, 0x01u });

	// Globals: 0 = mut counter (10), 1 = const version (3)
	ByteVec globals;
	encodeUleb128(globals, 2u);
	encodeGlobal(globals, kI32, true, 10);
	encodeGlobal(globals, kI32, false, 3);
	emitSection(ds, 6, globals);

	// Exports
	ByteVec exports;
	encodeUleb128(exports, 8u);
	encodeExport(exports, "memory", kExportMem, 0u);
	encodeExport(exports, "counter", kExportGlobal, 0u);
	encodeExport(exports, "version", kExportGlobal, 1u);
	encodeExport(exports, "add", kExportFunc, 0u);
	encodeExport(exports, "trap_now", kExportFunc, 1u);
	encodeExport(exports, "label", kExportFunc, 2u);
	encodeExport(exports, "m_scale", kExportFunc, 3u);
	encodeExport(exports, "m_dispose", kExportFunc, 4u);
	emitSection(ds, 7, exports);

	// Code
	ByteVec code;
	encodeUleb128(code, 5u);
	// 0: add
	encodeFuncBody(code, { 0x00u }, { 0x20u, 0x00u, 0x20u, 0x01u, 0x6Au });
	// 1: trap_now (unreachable; i32.const 0)
	encodeFuncBody(code, { 0x00u }, { 0x00u, 0x41u, 0x00u });
	// 2: label -> DelegateSlice::pack(64, 10)
	{
		ByteVec expr;
		encodeI64Const(expr, DelegateSlice::pack(64u, 10u));
		encodeFuncBody(code, { 0x00u }, expr);
	}
	// 3: m_scale(self, x) -> (self + 1) * x
	encodeFuncBody(code, { 0x00u }, {
		0x20u, 0x00u, 0x41u, 0x01u, 0x6Au, // local.get 0 + 1
		0x20u, 0x01u, 0x6Cu               // * local.get 1
	});
	// 4: m_dispose(self) -> counter = counter + self + 100
	{
		ByteVec expr = { 0x23u, 0x00u, 0x20u, 0x00u, 0x6Au };
		encodeI32Const(expr, 100);
		expr.push_back(0x6Au);
		expr.push_back(0x24u);
		expr.push_back(0x00u);
		encodeFuncBody(code, { 0x00u }, expr);
	}
	emitSection(ds, 10, code);

	// Data segment: "Hello Wasm" at offset 64
	ByteVec data;
	encodeUleb128(data, 1u);
	encodeActiveData(data, 64u, "Hello Wasm");
	emitSection(ds, 11, data);

	return finishWasmBinary(dev);
}

//! Minimal valid Component Model binary exporting add(s32, s32) -> s32.
std::vector<std::byte> buildAddComponentBytes()
{
	// Embedded core module exporting add(i32, i32) -> i32.
	Euph::Io::MemoryDevice coreDev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> coreDs(coreDev);
	emitCorePreamble(coreDs);
	ByteVec cTypes;
	encodeUleb128(cTypes, 1u);
	encodeFuncType(cTypes, { kI32, kI32 }, { kI32 });
	emitSection(coreDs, 1, cTypes);
	emitSection(coreDs, 3, { 0x01u, 0x00u });
	ByteVec cExp;
	encodeUleb128(cExp, 1u);
	encodeExport(cExp, "add", kExportFunc, 0u);
	emitSection(coreDs, 7, cExp);
	ByteVec cCode;
	encodeUleb128(cCode, 1u);
	encodeFuncBody(cCode, { 0x00u }, { 0x20u, 0x00u, 0x20u, 0x01u, 0x6Au });
	emitSection(coreDs, 10, cCode);
	const auto coreBytes = finishWasmBinary(coreDev);

	// Component preamble: \0asm + version 0x0d 0x00 + layer 0x01 0x00
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> ds(dev);
	const std::uint8_t magic[8] = { 0x00, 0x61, 0x73, 0x6D, 0x0D, 0x00, 0x01, 0x00 };
	for (std::uint8_t b : magic) {
		ds << b;
	}

	// Section 1: core module
	ByteVec corePayload;
	corePayload.reserve(coreBytes.size());
	for (std::byte b : coreBytes) {
		corePayload.push_back(static_cast<std::uint8_t>(b));
	}
	emitSection(ds, 1, corePayload);

	// Section 2: core instance 0 = instantiate core module 0 with 0 args
	emitSection(ds, 2, { 0x01u, 0x00u, 0x00u, 0x00u });

	// Section 6: alias core func "add" from core instance 0 (sort 0x00 0x00, target 0x01 = coreexport)
	ByteVec aliasPayload = { 0x01u, 0x00u, 0x00u, 0x01u, 0x00u };
	encodeName(aliasPayload, "add");
	emitSection(ds, 6, aliasPayload);

	// Section 7: component func type (param "a" s32) (param "b" s32) (result s32)
	ByteVec typePayload = { 0x01u, 0x40u, 0x02u };
	encodeName(typePayload, "a");
	typePayload.push_back(0x7Au); // s32
	encodeName(typePayload, "b");
	typePayload.push_back(0x7Au); // s32
	typePayload.push_back(0x00u); // single unnamed result
	typePayload.push_back(0x7Au); // s32
	emitSection(ds, 7, typePayload);

	// Section 8: canon lift (0x00 0x00) core func 0 with 0 opts as type 0
	emitSection(ds, 8, { 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u });

	// Section 11: component export "add" (exportname kind 0x00) -> func (sort 0x01) idx 0, no type ascription
	ByteVec exportPayload = { 0x01u, 0x00u };
	encodeName(exportPayload, "add");
	exportPayload.push_back(0x01u); // func sort
	exportPayload.push_back(0x00u); // idx 0
	exportPayload.push_back(0x00u); // no extern desc
	emitSection(ds, 11, exportPayload);

	return finishWasmBinary(dev);
}

//! Core module implementing an editable 3-row, 2-column inventory GUI data model.
std::vector<std::byte> buildInventoryModelModule()
{
	using Mh::Scripting::Wasm::DelegateSlice;

	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> ds(dev);
	emitCorePreamble(ds);

	// Types:
	// 0: () -> i32
	// 1: (i32, i32, i32) -> i32
	// 2: (i32, i32, i32) -> i64
	// 3: (i32, i32, i32, i32, i32) -> i32
	// 4: (i32, i32) -> i32
	// 5: (i32) -> i32
	// 6: (i32, i32) -> ()
	ByteVec types;
	encodeUleb128(types, 7u);
	encodeFuncType(types, {}, { kI32 });
	encodeFuncType(types, { kI32, kI32, kI32 }, { kI32 });
	encodeFuncType(types, { kI32, kI32, kI32 }, { kI64 });
	encodeFuncType(types, { kI32, kI32, kI32, kI32, kI32 }, { kI32 });
	encodeFuncType(types, { kI32, kI32 }, { kI32 });
	encodeFuncType(types, { kI32 }, { kI32 });
	encodeFuncType(types, { kI32, kI32 }, {});
	emitSection(ds, 1, types);

	// Functions:
	// 0: rowCount (type 0)
	// 1: columnCount (type 0)
	// 2: dataKind (type 1)
	// 3: data (type 2)
	// 4: dataInt (type 1)
	// 5: setData (type 3)
	// 6: flags (type 4)
	// 7: headerData (type 2)
	// 8: alloc (type 5)
	// 9: free (type 6)
	ByteVec funcs;
	encodeUleb128(funcs, 10u);
	funcs.push_back(0u);
	funcs.push_back(0u);
	funcs.push_back(1u);
	funcs.push_back(2u);
	funcs.push_back(1u);
	funcs.push_back(3u);
	funcs.push_back(4u);
	funcs.push_back(2u);
	funcs.push_back(5u);
	funcs.push_back(6u);
	emitSection(ds, 3, funcs);

	// Memory 0: min 1 page
	emitSection(ds, 5, { 0x01u, 0x00u, 0x01u });

	// Globals:
	// 0: mut row0Ptr = 64
	// 1: mut row0Len = 5
	// 2: mut allocPtr = 256
	// 3: mut freeCount = 0
	// 4: mut check0 = 1 (CheckState::Checked)
	ByteVec globals;
	encodeUleb128(globals, 5u);
	encodeGlobal(globals, kI32, true, 64);
	encodeGlobal(globals, kI32, true, 5);
	encodeGlobal(globals, kI32, true, 256);
	encodeGlobal(globals, kI32, true, 0);
	encodeGlobal(globals, kI32, true, 1);
	emitSection(ds, 6, globals);

	// Exports
	ByteVec exports;
	encodeUleb128(exports, 12u);
	encodeExport(exports, "memory", kExportMem, 0u);
	encodeExport(exports, "freeCount", kExportGlobal, 3u);
	encodeExport(exports, "rowCount", kExportFunc, 0u);
	encodeExport(exports, "columnCount", kExportFunc, 1u);
	encodeExport(exports, "dataKind", kExportFunc, 2u);
	encodeExport(exports, "data", kExportFunc, 3u);
	encodeExport(exports, "dataInt", kExportFunc, 4u);
	encodeExport(exports, "setData", kExportFunc, 5u);
	encodeExport(exports, "flags", kExportFunc, 6u);
	encodeExport(exports, "headerData", kExportFunc, 7u);
	encodeExport(exports, "alloc", kExportFunc, 8u);
	encodeExport(exports, "free", kExportFunc, 9u);
	emitSection(ds, 7, exports);

	// Code
	ByteVec code;
	encodeUleb128(code, 10u);

	// 0: rowCount() -> 3
	encodeFuncBody(code, { 0x00u }, { 0x41u, 0x03u });
	// 1: columnCount() -> 2
	encodeFuncBody(code, { 0x00u }, { 0x41u, 0x02u });

	// 2: dataKind(row, col, role) -> Display(0) => Text(1), CheckState(4) => CheckState(5), else 0
	{
		ByteVec expr = {
			0x20u, 0x02u, 0x45u, // if (role == 0)
			0x04u, kI32,
			0x41u, 0x01u,        // Text
			0x05u,               // else
			0x20u, 0x02u, 0x41u, 0x04u, 0x46u, // if (role == 4)
			0x04u, kI32,
			0x41u, 0x05u,        // CheckState
			0x05u,
			0x41u, 0x00u,        // Invalid
			0x0Bu,
			0x0Bu
		};
		encodeFuncBody(code, { 0x00u }, expr);
	}

	// 3: data(row, col, role) -> i64
	{
		ByteVec expr;
		// if (row == 99) unreachable;
		expr.push_back(0x20u); expr.push_back(0x00u);
		encodeI32Const(expr, 99);
		expr.push_back(0x46u); // i32.eq
		expr.push_back(0x04u); expr.push_back(0x40u); // if void
		expr.push_back(0x00u); // unreachable
		expr.push_back(0x0Bu); // end if

		// if (row == 0) return (i64(row0Len) << 32) | i64(row0Ptr)
		encodeBytes(expr, {
			0x20u, 0x00u, 0x45u,
			0x04u, kI64,
			0x23u, 0x01u, 0xADu, // row0Len -> i64.extend_i32_u
			0x42u, 0x20u, 0x86u, // << 32
			0x23u, 0x00u, 0xADu, // row0Ptr -> i64.extend_i32_u
			0x84u,               // i64.or
			0x05u,
			// else if (row == 1) return "Shield" (80, 6)
			0x20u, 0x00u, 0x41u, 0x01u, 0x46u,
			0x04u, kI64
		});
		encodeI64Const(expr, DelegateSlice::pack(80u, 6u));
		encodeBytes(expr, {
			0x05u,
			// else if (row == 2) return "Potion" (96, 6)
			0x20u, 0x00u, 0x41u, 0x02u, 0x46u,
			0x04u, kI64
		});
		encodeI64Const(expr, DelegateSlice::pack(96u, 6u));
		encodeBytes(expr, {
			0x05u,
			0x42u, 0x00u, // return 0
			0x0Bu,
			0x0Bu,
			0x0Bu
		});
		encodeFuncBody(code, { 0x00u }, expr);
	}

	// 4: dataInt(row, col, role) -> check0
	encodeFuncBody(code, { 0x00u }, { 0x23u, 0x04u });

	// 5: setData(row, col, role, ptr, len) -> copy bytes into offset 512, update row0Ptr/row0Len
	{
		// local 5 = i (i32)
		ByteVec locals = { 0x01u, 0x01u, kI32 };
		ByteVec expr = {
			// if (row != 0 || len > 64) return 0
			0x20u, 0x00u, 0x41u, 0x00u, 0x47u, // row != 0
			0x04u, 0x40u,
			0x41u, 0x00u, 0x0Fu, // return 0
			0x0Bu,
			0x20u, 0x04u
		};
		encodeI32Const(expr, 64);
		expr.push_back(0x4Bu); // i32.gt_u
		encodeBytes(expr, {
			0x04u, 0x40u,
			0x41u, 0x00u, 0x0Fu,
			0x0Bu,
			// loop: while (i < len) mem[512 + i] = mem[ptr + i]; i++;
			0x41u, 0x00u, 0x21u, 0x05u, // i = 0
			0x02u, 0x40u,               // block $exit
			0x03u, 0x40u,               // loop $loop
			0x20u, 0x05u, 0x20u, 0x04u, 0x4Fu, // i >= len (i32.ge_u)
			0x0Du, 0x01u,               // br_if $exit
			// addr dst = 512 + i
			0x41u
		});
		encodeSleb128(expr, 512);
		encodeBytes(expr, {
			0x20u, 0x05u, 0x6Au,
			// val = mem[ptr + i]
			0x20u, 0x03u, 0x20u, 0x05u, 0x6Au,
			0x2Du, 0x00u, 0x00u, // i32.load8_u
			0x3Au, 0x00u, 0x00u, // i32.store8
			0x20u, 0x05u, 0x41u, 0x01u, 0x6Au, 0x21u, 0x05u, // i++
			0x0Cu, 0x00u,        // br $loop
			0x0Bu,               // end loop
			0x0Bu,               // end block
			0x41u
		});
		encodeSleb128(expr, 512);
		encodeBytes(expr, {
			0x24u, 0x00u,        // global.set row0Ptr = 512
			0x20u, 0x04u, 0x24u, 0x01u, // global.set row0Len = len
			0x41u, 0x01u         // return 1
		});
		encodeFuncBody(code, locals, expr);
	}

	// 6: flags(row, col) -> Selectable(1) | Editable(2) | Enabled(4) = 7
	encodeFuncBody(code, { 0x00u }, { 0x41u, 0x07u });

	// 7: headerData(section, orientation, role) -> "Items" (128, 5)
	{
		ByteVec expr;
		encodeI64Const(expr, DelegateSlice::pack(128u, 5u));
		encodeFuncBody(code, { 0x00u }, expr);
	}

	// 8: alloc(size) -> ptr = allocPtr; allocPtr += size; return ptr
	encodeFuncBody(code, { 0x01u, 0x01u, kI32 }, {
		0x23u, 0x02u, 0x22u, 0x01u, // tee local 1 = allocPtr
		0x20u, 0x00u, 0x6Au,        // + size
		0x24u, 0x02u,               // global.set allocPtr
		0x20u, 0x01u                // return old ptr
	});

	// 9: free(ptr, size) -> freeCount++
	encodeFuncBody(code, { 0x00u }, {
		0x23u, 0x03u, 0x41u, 0x01u, 0x6Au, 0x24u, 0x03u
	});

	emitSection(ds, 10, code);

	// Data segments
	ByteVec data;
	encodeUleb128(data, 4u);
	encodeActiveData(data, 64u, "Sword");
	encodeActiveData(data, 80u, "Shield");
	encodeActiveData(data, 96u, "Potion");
	encodeActiveData(data, 128u, "Items");
	emitSection(ds, 11, data);

	return finishWasmBinary(dev);
}

//! Core module hosting multiple list model instances differentiated by `self: i32`.
std::vector<std::byte> buildMultiInstanceModelModule()
{
	using Mh::Scripting::Wasm::DelegateSlice;

	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> ds(dev);
	emitCorePreamble(ds);

	// Types:
	// 0: (i32) -> i32              rowCount(self)
	// 1: (i32, i32, i32, i32) -> i64 data(self, row, col, role)
	ByteVec types;
	encodeUleb128(types, 2u);
	encodeFuncType(types, { kI32 }, { kI32 });
	encodeFuncType(types, { kI32, kI32, kI32, kI32 }, { kI64 });
	emitSection(ds, 1, types);

	emitSection(ds, 3, { 0x02u, 0x00u, 0x01u });
	emitSection(ds, 5, { 0x01u, 0x00u, 0x01u });

	ByteVec exports;
	encodeUleb128(exports, 3u);
	encodeExport(exports, "memory", kExportMem, 0u);
	encodeExport(exports, "rowCount", kExportFunc, 0u);
	encodeExport(exports, "data", kExportFunc, 1u);
	emitSection(ds, 7, exports);

	ByteVec code;
	encodeUleb128(code, 2u);
	// rowCount(self): self == 0 ? 2 : 5
	encodeFuncBody(code, { 0x00u }, {
		0x20u, 0x00u, 0x45u,
		0x04u, kI32,
		0x41u, 0x02u,
		0x05u,
		0x41u, 0x05u,
		0x0Bu
	});
	// data(self, row, col, role): self == 0 ? "Alpha"(64,5) : "Omega"(80,5)
	{
		ByteVec expr = { 0x20u, 0x00u, 0x45u, 0x04u, kI64 };
		encodeI64Const(expr, DelegateSlice::pack(64u, 5u));
		expr.push_back(0x05u);
		encodeI64Const(expr, DelegateSlice::pack(80u, 5u));
		expr.push_back(0x0Bu);
		encodeFuncBody(code, { 0x00u }, expr);
	}
	emitSection(ds, 10, code);

	ByteVec data;
	encodeUleb128(data, 2u);
	encodeActiveData(data, 64u, "Alpha");
	encodeActiveData(data, 80u, "Omega");
	emitSection(ds, 11, data);

	return finishWasmBinary(dev);
}

} // namespace

TEST_CASE("Wasm::Delegate handles calls, missing exports, prefix, self, globals, memory, traps, and release",
		  "[scripting][wasm][delegate]")
{
	using namespace Mh::Scripting::Wasm;

	// Default-constructed delegate is dead and safe to query.
	Delegate empty;
	REQUIRE_FALSE(empty.alive());
	REQUIRE_FALSE(empty.hasMethod("add"));
	REQUIRE_FALSE(empty.methodParamCount("add").has_value());
	REQUIRE_FALSE(empty.tryCall<std::int32_t>("add", 1, 2).has_value());
	bool found = true;
	REQUIRE_FALSE(empty.callValues("add", {}, nullptr, &found));
	REQUIRE_FALSE(found);
	REQUIRE(empty.memory() == nullptr);
	empty.release(); // idempotent

	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	const auto bytes = buildDelegateCoreModule();
	auto module = runtime->loadBytes(bytes);
	REQUIRE(module != nullptr);
	WASM::RegistryImportResolver imports;
	WASM::ModuleInstance& instance = runtime->instantiate(*module, imports);

	{
		Delegate d(instance);
		REQUIRE(d.alive());
		REQUIRE(d.hasMethod("add"));
		REQUIRE_FALSE(d.hasMethod("nope"));
		REQUIRE(d.methodParamCount("add").value_or(99u) == 2u);

		REQUIRE(d.tryCall<std::int32_t>("add", 19, 23).value_or(0) == 42);
		REQUIRE_FALSE(d.tryCall<std::int32_t>("nope", 1).has_value());
		REQUIRE(d.callOr<std::int32_t>("nope", -7, 1) == -7);

		found = true;
		REQUIRE_FALSE(d.callValues("nope", {}, nullptr, &found));
		REQUIRE_FALSE(found);

		// Arity mismatch throws runtime_error; trap throws WASM::Trap.
		REQUIRE_THROWS_AS(d.tryCall<std::int32_t>("add", 1), std::runtime_error);
		REQUIRE_THROWS_AS(d.tryCall<std::int32_t>("trap_now"), WASM::Trap);

		// Linear-memory packed UTF-8 slice and bounds/overflow rejection.
		const auto packed = d.tryCall<std::uint64_t>("label");
		REQUIRE(packed.has_value());
		REQUIRE(d.readPackedUtf8(*packed).value_or("") == "Hello Wasm");
		REQUIRE_FALSE(d.readPackedUtf8(0u).has_value());
		REQUIRE_FALSE(d.readUtf8(0xFFFFFFF8u, 16u).has_value());
		REQUIRE(d.writeUtf8(256u, 32u, "WasmDelegate"));
		REQUIRE(d.readUtf8(256u, 12u).value_or("") == "WasmDelegate");
		REQUIRE_FALSE(d.writeUtf8(0xFFFFFFFCu, 16u, "boom"));

		// Exported globals: mutable succeeds, immutable is refused.
		WASM::Value g{};
		REQUIRE(d.readGlobal("counter", g));
		REQUIRE(g.i32 == 10);
		g.kind = WASM::ValueTypeCode::I32;
		g.i32 = 77;
		REQUIRE(d.writeGlobal("counter", g));
		REQUIRE(d.readGlobal("counter", g));
		REQUIRE(g.i32 == 77);
		g.i32 = 99;
		REQUIRE_FALSE(d.writeGlobal("version", g));
		REQUIRE(d.readGlobal("version", g));
		REQUIRE(g.i32 == 3);

		// Prefixed + selfHandle instances with dispose hook invoked once on release().
		DelegateOptions optsA;
		optsA.prefix = "m_";
		optsA.selfHandle = std::int32_t{ 2 };
		optsA.disposeMethod = "dispose";
		Delegate dA(instance, optsA);
		DelegateOptions optsB;
		optsB.prefix = "m_";
		optsB.selfHandle = std::int32_t{ 4 };
		optsB.disposeMethod = "dispose";
		Delegate dB(instance, optsB);

		REQUIRE(dA.methodParamCount("scale").value_or(99u) == 1u);
		REQUIRE(dA.tryCall<std::int32_t>("scale", 5).value_or(0) == 15); // (2 + 1) * 5
		REQUIRE(dB.tryCall<std::int32_t>("scale", 5).value_or(0) == 25); // (4 + 1) * 5

		dA.release();
		dA.release(); // idempotent: must not dispose twice
		REQUIRE_FALSE(dA.alive());
		REQUIRE(d.readGlobal("counter", g));
		REQUIRE(g.i32 == 179); // 77 + (2 + 100)

		dB.release();
		REQUIRE(d.readGlobal("counter", g));
		REQUIRE(g.i32 == 283); // 179 + (4 + 100)

		d.release();
		REQUIRE_FALSE(d.alive());
	}
}

TEST_CASE("Wasm::ComponentDelegate invokes flat component exports safely",
		  "[scripting][wasm][delegate]")
{
	using namespace Mh::Scripting::Wasm;

	ComponentDelegate empty;
	REQUIRE_FALSE(empty.alive());
	REQUIRE_FALSE(empty.hasMethod("add"));
	REQUIRE_FALSE(empty.tryCall<std::int32_t>("add", 1, 2).has_value());
	empty.release();

	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	const auto compBytes = buildAddComponentBytes();
	auto loaded = runtime->loadComponentBytes(compBytes);
	REQUIRE(loaded != nullptr);
	WASM::ComponentInstanceHandle& compInst = runtime->instantiateComponent(*loaded);

	ComponentDelegate d(compInst);
	REQUIRE(d.alive());
	REQUIRE(d.hasMethod("add"));
	REQUIRE_FALSE(d.hasMethod("missing"));
	REQUIRE(d.tryCall<std::int32_t>("add", 15, 27).value_or(0) == 42);
	REQUIRE_FALSE(d.tryCall<std::int32_t>("missing", 1).has_value());
	REQUIRE(d.callOr<std::int32_t>("missing", -3, 1) == -3);
	d.release();
	REQUIRE_FALSE(d.alive());
}

TEST_CASE("WasmListModel and WasmTableModel delegate Lotte::Gui::AbstractItemModel to Wasm",
		  "[scripting][wasm][delegate]")
{
	using namespace Mh::Scripting::Wasm;
	using namespace Lotte::Gui;

	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	const auto bytes = buildInventoryModelModule();
	auto module = runtime->loadBytes(bytes);
	REQUIRE(module != nullptr);
	WASM::RegistryImportResolver imports;
	WASM::ModuleInstance& instance = runtime->instantiate(*module, imports);

	DelegateOptions opts;
	opts.allocMethod = "alloc";
	opts.freeMethod = "free";

	std::string lastErrorMethod;
	WasmModelCallbacks callbacks;
	callbacks.onError = [&](std::string_view method, std::string_view) {
		lastErrorMethod = std::string(method);
	};

	WasmListModel listModel(instance, opts, callbacks);
	WasmTableModel tableModel(instance, 0, opts, callbacks);

	AbstractItemModel* baseList = &listModel;
	AbstractItemModel* baseTable = &tableModel;

	REQUIRE(baseList->rowCount() == 3);
	REQUIRE(baseList->columnCount() == 1);
	REQUIRE(baseTable->rowCount() == 3);
	REQUIRE(baseTable->columnCount() == 2);

	REQUIRE(baseList->data(baseList->index(0, 0), ItemRole::Display).text() == "Sword");
	REQUIRE(baseList->data(baseList->index(1, 0), ItemRole::Display).text() == "Shield");
	REQUIRE(baseList->data(baseList->index(2, 0), ItemRole::Display).text() == "Potion");
	REQUIRE(baseList->data(baseList->index(0, 0), ItemRole::CheckState).number() == double(CheckState::Checked));

	const ItemFlags expectedFlags = ItemFlag::Selectable | ItemFlag::Editable | ItemFlag::Enabled;
	REQUIRE(baseList->flags(baseList->index(0, 0)) == expectedFlags);
	REQUIRE(baseList->headerData(0, ItemOrientation::Horizontal, ItemRole::Display) == "Items");

	// setData stages UTF-8 via alloc(), guest copies into offset 512, ScopeGuard invokes free().
	REQUIRE(baseList->setData(baseList->index(0, 0), ItemData("Excalibur"), ItemRole::Display));
	REQUIRE(baseList->data(baseList->index(0, 0), ItemRole::Display).text() == "Excalibur");
	WASM::Value freeCountVal{};
	REQUIRE(listModel.delegate().readGlobal("freeCount", freeCountVal));
	REQUIRE(freeCountVal.i32 == 1);

	// Deliberate trap on row 99 must be contained and reported, never thrown out of data().
	const ItemIndex trapIdx(99, 0, 0u, baseList);
	REQUIRE_FALSE(baseList->data(trapIdx, ItemRole::Display).isValid());
	REQUIRE(lastErrorMethod == "data");

	// Change signals emit cleanly.
	int resets = 0;
	int changes = 0;
	auto resetConn = baseList->modelReset.connect([&]() { ++resets; });
	auto changeConn = baseList->dataChanged.connect([&](ItemIndex, ItemIndex, std::vector<ItemRole>) { ++changes; });
	listModel.notifyReset();
	listModel.notifyDataChanged(0, 0, 0, 0, { ItemRole::Display });
	REQUIRE(resets == 1);
	REQUIRE(changes == 1);

	// Teardown detaches cleanly before runtime destruction.
	tableModel.releaseDelegate();
	listModel.releaseDelegate();
	REQUIRE_FALSE(listModel.alive());
	REQUIRE(baseList->rowCount() == 0);
	REQUIRE_FALSE(baseList->data(ItemIndex(0, 0, 0u, baseList), ItemRole::Display).isValid());
	REQUIRE_FALSE(baseList->setData(ItemIndex(0, 0, 0u, baseList), ItemData("Nope"), ItemRole::Display));
}

TEST_CASE("Multiple WasmListModel instances share one ModuleInstance via selfHandle",
		  "[scripting][wasm][delegate]")
{
	using namespace Mh::Scripting::Wasm;
	using namespace Lotte::Gui;

	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	const auto bytes = buildMultiInstanceModelModule();
	auto module = runtime->loadBytes(bytes);
	REQUIRE(module != nullptr);
	WASM::RegistryImportResolver imports;
	WASM::ModuleInstance& instance = runtime->instantiate(*module, imports);

	DelegateOptions opts0;
	opts0.selfHandle = std::int32_t{ 0 };
	DelegateOptions opts1;
	opts1.selfHandle = std::int32_t{ 1 };

	WasmListModel modelA(instance, opts0);
	WasmListModel modelB(instance, opts1);

	REQUIRE(modelA.rowCount() == 2);
	REQUIRE(modelB.rowCount() == 5);
	REQUIRE(modelA.data(modelA.index(0, 0), ItemRole::Display).text() == "Alpha");
	REQUIRE(modelB.data(modelB.index(0, 0), ItemRole::Display).text() == "Omega");

	modelA.releaseDelegate();
	modelB.releaseDelegate();
}
