/**
 * @file ScriptingAltDelegationTests.cpp
 * @brief Verification of Delegation and Composition across Lua, Ruby, Python, and WasmJIT
 *        plus `Tools/ScriptingGen` delegate adapter emission.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <DescriptorIr.hpp>
#include <EmitLua.hpp>
#include <EmitPython.hpp>
#include <EmitRuby.hpp>

#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/PhysFS.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Scripting/Wasm/WasmCompositeWidget.hpp>
#include <WasmBase/WasmRegistryImportResolver.hpp>
#include <WasmBase/WasmRuntime.hpp>

#ifdef MH_SCRIPTING_HAS_LUA
#include <Scripting/Lua/LuaCompositeWidget.hpp>
#include <Scripting/Lua/LuaCore.hpp>
#include <Scripting/Lua/LuaDelegate.hpp>
#include <Scripting/Lua/LuaItemModel.hpp>
#endif

#ifdef MH_SCRIPTING_HAS_RUBY
#include <Scripting/Ruby/RubyCompositeWidget.hpp>
#include <Scripting/Ruby/RubyCore.hpp>
#include <Scripting/Ruby/RubyDelegate.hpp>
#include <Scripting/Ruby/RubyItemModel.hpp>
#endif

#ifdef MH_SCRIPTING_HAS_PYTHON
#include <Scripting/Python/PythonCompositeWidget.hpp>
#include <Scripting/Python/PythonCore.hpp>
#include <Scripting/Python/PythonDelegate.hpp>
#include <Scripting/Python/PythonItemModel.hpp>
#endif

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

class DummyNonPhysFs final : public Elv::Io::System {
public:
	Elv::Io::Device* open(const char*, Elv::Io::Mode) override { return nullptr; }
	Elv::Io::uDevice openUnique(const char*, Elv::Io::Mode, std::pmr::memory_resource*) override { return {}; }
	Elv::Io::sDevice openShared(const char*, Elv::Io::Mode, std::pmr::memory_resource*) override { return {}; }
	bool exists(const char*) override { return false; }
	char separator() const override { return '/'; }
	void enumerate(const char*, bool, FilenameCallback) override {}
	void enumerate(const char*, FilesystemCallback) override {}
	bool isDirectory(const char*) override { return false; }
	bool isSymlink(const char*) override { return false; }
	bool isFile(const char*) override { return false; }
	bool mkdir(const char*) override { return false; }
	bool remove(const char*) override { return false; }
};

class DummyChildWidget final : public Lotte::Gui::Widget {
public:
	bool clicked = false;
	glm::fvec2 lastOffset{ 0.0f };
	bool isSelectable = true;

	bool onClick(const glm::fvec2& offset, std::uint8_t, std::uint8_t, std::uint8_t) override
	{
		clicked = true;
		lastOffset = offset;
		return true;
	}
	Lotte::Gui::Widget* focusTargetAt(const glm::fvec2&) override
	{
		return isSelectable ? this : nullptr;
	}
	void render(Lotte::Gui::GuiRenderer&) override {}
	void timedUpdate(float) override {}
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}
};

std::string readSampleDescriptorText()
{
	const std::filesystem::path p = std::filesystem::path(UNITTESTS_SOURCE_ROOT)
		/ "Tools" / "ScriptingGen" / "examples" / "sample_widget.json";
	std::ifstream in(p);
	REQUIRE(in.good());
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

using ByteVec = std::vector<std::uint8_t>;

void emitUleb(ByteVec& out, std::uint32_t value)
{
	do {
		std::uint8_t b = static_cast<std::uint8_t>(value & 0x7Fu);
		value >>= 7;
		if (value != 0u) b |= 0x80u;
		out.push_back(b);
	} while (value != 0u);
}

void emitWasmSec(Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device>& ds,
				 std::uint8_t id, const ByteVec& payload)
{
	ds << id;
	ByteVec sz;
	emitUleb(sz, static_cast<std::uint32_t>(payload.size()));
	for (std::uint8_t b : sz) ds << b;
	for (std::uint8_t b : payload) ds << b;
}

//! Core module exporting onClick(f32, f32, i32, i32, i32) -> i32 returning 1 (or trapping when button == 9).
std::vector<std::byte> buildCompositeWasmModule()
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	Elv::Io::DataStream<Elv::Util::Endian::Little, Elv::Io::Device> ds(dev);
	const std::uint8_t magic[8] = { 0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00 };
	for (std::uint8_t b : magic) ds << b;

	// Type 0: (f32, f32, i32, i32, i32) -> i32
	emitWasmSec(ds, 1, { 0x01u, 0x60u, 0x05u, 0x7Du, 0x7Du, 0x7Fu, 0x7Fu, 0x7Fu, 0x01u, 0x7Fu });
	// Func 0: type 0
	emitWasmSec(ds, 3, { 0x01u, 0x00u });
	// Export "onClick" -> func 0
	{
		ByteVec exp = { 0x01u, 0x07u, 'o', 'n', 'C', 'l', 'i', 'c', 'k', 0x00u, 0x00u };
		emitWasmSec(ds, 7, exp);
	}
	// Body: if (local.get 2 == 9) unreachable; return 1;
	{
		ByteVec body = {
			0x00u,
			0x20u, 0x02u, 0x41u, 0x09u, 0x46u,
			0x04u, 0x40u, 0x00u, 0x0Bu,
			0x41u, 0x01u, 0x0Bu
		};
		ByteVec code = { 0x01u };
		emitUleb(code, static_cast<std::uint32_t>(body.size()));
		for (std::uint8_t b : body) code.push_back(b);
		emitWasmSec(ds, 10, code);
	}

	const std::size_t n = dev.size();
	dev.seek(0, Elv::Io::SeekOrigin::SET);
	std::vector<std::byte> out(n);
	if (n > 0u) dev.read(out.data(), 1u, n);
	return out;
}

} // namespace

TEST_CASE("ScriptingGen emits Lua, Ruby, and Python delegate adapters deterministically",
		  "[scripting][delegate][generator]")
{
	using namespace Mh::ScriptingGen;

	const ModuleDescriptor desc = parseDescriptorJson(readSampleDescriptorText());

	const std::string luaH1 = emitLuaHeader(desc);
	REQUIRE(luaH1 == emitLuaHeader(desc));
	REQUIRE(luaH1.find("#include <Scripting/Lua/LuaDelegate.hpp>") != std::string::npos);
	REQUIRE(luaH1.find("class ItemModelDelegateLuaAdapter final : public ::Demo::AbstractItemModel") != std::string::npos);
	REQUIRE(luaH1.find("delegate_.tryCall<std::int32_t>(\"rowCount\")") != std::string::npos);
	REQUIRE(luaH1.find("delegate_.tryCall<std::optional<std::string>>(\"label\", row)") != std::string::npos);

	const std::string rubyH1 = emitRubyHeader(desc);
	REQUIRE(rubyH1 == emitRubyHeader(desc));
	REQUIRE(rubyH1.find("#include <Scripting/Ruby/RubyDelegate.hpp>") != std::string::npos);
	REQUIRE(rubyH1.find("class ItemModelDelegateRubyAdapter final : public ::Demo::AbstractItemModel") != std::string::npos);
	REQUIRE(rubyH1.find("delegate_.tryCall<std::int32_t>(\"rowCount\")") != std::string::npos);
	REQUIRE(rubyH1.find("delegate_.tryCall<std::optional<std::string>>(\"label\", row)") != std::string::npos);

	const std::string pyH1 = emitPythonHeader(desc);
	REQUIRE(pyH1 == emitPythonHeader(desc));
	REQUIRE(pyH1.find("#include <Scripting/Python/PythonDelegate.hpp>") != std::string::npos);
	REQUIRE(pyH1.find("class ItemModelDelegatePythonAdapter final : public ::Demo::AbstractItemModel") != std::string::npos);
	REQUIRE(pyH1.find("delegate_.tryCall<std::int32_t>(\"rowCount\")") != std::string::npos);
	REQUIRE(pyH1.find("delegate_.tryCall<std::optional<std::string>>(\"label\", row)") != std::string::npos);
}

TEST_CASE("WasmCompositeWidget forwards child clicks and traps safely",
		  "[scripting][delegate][wasm]")
{
	using namespace Mh::Scripting::Wasm;

	auto runtime = WASM::Runtime::create("sljit");
	REQUIRE(runtime != nullptr);
	const auto bytes = buildCompositeWasmModule();
	auto mod = runtime->loadBytes(bytes);
	REQUIRE(mod != nullptr);
	WASM::RegistryImportResolver imports;
	WASM::ModuleInstance& instance = runtime->instantiate(*mod, imports);

	std::string trappedMethod;
	WasmCompositeWidget composite(instance, {}, [&](std::string_view m, std::string_view) {
		trappedMethod = std::string(m);
	});
	composite.setBounds(glm::fvec2(10.0f, 10.0f), glm::fvec2(100.0f, 100.0f), Lotte::Gui::BoundsSpecified::All);

	DummyChildWidget child;
	child.setBounds(glm::fvec2(20.0f, 20.0f), glm::fvec2(30.0f, 30.0f), Lotte::Gui::BoundsSpecified::All);
	composite.addChild(&child);
	REQUIRE(child.parent() == &composite);
	REQUIRE(composite.focusTargetAt(glm::fvec2(15.0f, 15.0f)) == &child);

	REQUIRE(composite.onClick(glm::fvec2(15.0f, 15.0f), 1, 1, 1));
	REQUIRE(child.clicked);
	REQUIRE(child.lastOffset.x == Catch::Approx(5.0f));
	REQUIRE(child.lastOffset.y == Catch::Approx(5.0f));

	// Outside child falls back to Wasm onClick.
	REQUIRE(composite.onClick(glm::fvec2(80.0f, 80.0f), 1, 1, 1));
	// Button 9 triggers trap -> contained and reported.
	REQUIRE_FALSE(composite.onClick(glm::fvec2(80.0f, 80.0f), 9, 1, 1));
	REQUIRE(trappedMethod == "onClick");

	REQUIRE(composite.removeChild(&child));
	REQUIRE(child.parent() == nullptr);
	composite.releaseDelegate();
	REQUIRE_FALSE(composite.alive());
}

#ifdef MH_SCRIPTING_HAS_LUA
TEST_CASE("Lua::Delegate, item models, and composite widget work with clean stack discipline",
		  "[scripting][delegate][lua]")
{
	using namespace Mh::Scripting::Lua;
	using namespace Lotte::Gui;

	DummyNonPhysFs io;
	Core core(io);
	lua_State* L = core.state();

	// Default dead delegate
	Delegate empty;
	REQUIRE_FALSE(empty.alive());
	REQUIRE_FALSE(empty.hasMethod("foo"));
	REQUIRE_FALSE(empty.tryCall<int>("foo").has_value());
	empty.release();

	core.eval(R"lua(
		target = {
			factor = 3,
			add = function(self, a, b) return (a + b) * self.factor end,
			boom = function(self) error("lua kaboom") end,
			optNil = function(self) return nil end,
			optText = function(self) return "hello" end,
			noop = function(self, x) self.last = x end
		}
		callableObj = setmetatable({}, {
			__call = function(_, self, v) return v + 10 end
		})
		target.viaMeta = callableObj
	)lua");

	const int baseTop = lua_gettop(L);
	lua_getglobal(L, "target");
	Delegate d(L, -1);
	lua_pop(L, 1);
	REQUIRE(lua_gettop(L) == baseTop);
	REQUIRE(d.alive());

	Delegate moved(std::move(d));
	REQUIRE_FALSE(d.alive());
	REQUIRE(moved.alive());

	REQUIRE(moved.hasMethod("add"));
	REQUIRE(moved.hasMethod("viaMeta"));
	REQUIRE_FALSE(moved.hasMethod("missing"));
	REQUIRE(moved.tryCall<int>("add", 2, 5).value_or(0) == 21);
	REQUIRE(moved.tryCall<int>("viaMeta", 5).value_or(0) == 15);
	REQUIRE_FALSE(moved.tryCall<int>("missing").has_value());
	REQUIRE(moved.callOr<int>("missing", -9) == -9);
	REQUIRE(moved.tryCallVoid("noop", 77));
	REQUIRE(moved.pushProperty("last"));
	REQUIRE(static_cast<int>(lua_tonumber(L, -1)) == 77);
	lua_pop(L, 1);

	// Optional return discrimination: present returning nil vs absent.
	auto optNil = moved.tryCall<std::optional<std::string>>("optNil");
	REQUIRE(optNil.has_value());
	REQUIRE_FALSE(optNil->has_value());
	auto optText = moved.tryCall<std::optional<std::string>>("optText");
	REQUIRE(optText.has_value());
	REQUIRE(optText->value_or("") == "hello");

	REQUIRE_THROWS_AS(moved.tryCall<int>("boom"), std::runtime_error);
	REQUIRE(lua_gettop(L) == baseTop);

	// Item models
	core.eval(R"lua(
		modelObj = {
			columns = 2,
			items = { "Sword", "Shield" },
			rowCount = function(self) return #self.items end,
			data = function(self, row, col, role, roleName)
				if row == 99 then error("bad row") end
				if role == 0 then return self.items[row + 1] end
				if role == 1 then return { text = "boxed" } end
				if role == 4 then return { checkState = 2 } end
				if role == 6 then return { 0.25, 0.5, 0.75, 1.0 } end
				if role == 7 then return { colour = { 1.0, 0.0, 0.0, 1.0 } } end
				if role == 8 then return 24 end
				if role == 256 then return true end
				return nil
			end,
			setData = function(self, row, col, val, role)
				self.items[row + 1] = tostring(val)
				return true
			end,
			flags = function(self, row, col)
				if row == 0 then return { "selectable", "editable", "enabled" } end
				return "selectable"
			end,
			headerData = function(self, section, orient, role)
				return orient .. ":" .. tostring(section)
			end,
			childId = function(self, pr, pc, pid, row, col) return 100 + row end,
			parent = function(self, row, col, id)
				if id == 100 then return { 0, 0 } end
				return nil
			end
		}
		clickLog = {}
		compObj = {
			onClick = function(self, x, y, btn, state, clicks)
				clickLog.x = x
				clickLog.btn = btn
				if btn == 9 then error("click boom") end
				return true
			end
		}
	)lua");

	std::string errMethod;
	LuaModelCallbacks cbs;
	cbs.onError = [&](std::string_view m, std::string_view) { errMethod = std::string(m); };

	lua_getglobal(L, "modelObj");
	LuaListModel listModel(L, -1, cbs);
	LuaTableModel tableModel(L, -1, 0, cbs);
	LuaItemModel itemModel(L, -1, 1, cbs);
	lua_pop(L, 1);

	REQUIRE(listModel.rowCount() == 2);
	REQUIRE(listModel.columnCount() == 1);
	REQUIRE(tableModel.columnCount() == 2);
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Display).text() == "Sword");
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Decoration).text() == "boxed");
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::CheckState).number() == Catch::Approx(2.0));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Background).colour().g == Catch::Approx(0.5f));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Foreground).colour().r == Catch::Approx(1.0f));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::SizeHint).number() == Catch::Approx(24.0));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::User).number() == Catch::Approx(1.0));
	REQUIRE_FALSE(listModel.data(listModel.index(0, 0), ItemRole::ToolTip).isValid());

	REQUIRE(listModel.setData(listModel.index(0, 0), ItemData("Axe"), ItemRole::Edit));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Display).text() == "Axe");
	REQUIRE(hasItemFlag(listModel.flags(listModel.index(0, 0)), ItemFlag::Editable));
	REQUIRE_FALSE(hasItemFlag(listModel.flags(listModel.index(1, 0)), ItemFlag::Editable));
	REQUIRE(listModel.headerData(1, ItemOrientation::Horizontal, ItemRole::Display) == "horizontal:1");

	// Error containment
	ItemIndex badIdx = listModel.index(0, 0);
	ItemIndex trapIdx(99, 0, 0, &listModel);
	(void)badIdx;
	REQUIRE_FALSE(listModel.data(trapIdx, ItemRole::Display).isValid());
	REQUIRE(errMethod == "data");

	// Signals
	int resetCount = 0;
	int changedCount = 0;
	auto c1 = listModel.modelReset.connect([&]() { ++resetCount; });
	auto c2 = listModel.dataChanged.connect([&](ItemIndex, ItemIndex, std::vector<ItemRole>) { ++changedCount; });
	listModel.notifyReset();
	listModel.notifyDataChanged(0, 0, 1, 0, { ItemRole::Display });
	REQUIRE(resetCount == 1);
	REQUIRE(changedCount == 1);
	(void)c1; (void)c2;

	// Tree hooks
	ItemIndex treeIdx = itemModel.index(0, 0);
	REQUIRE(treeIdx.internalId() == 100u);
	REQUIRE(itemModel.parent(treeIdx).isValid());
	REQUIRE(itemModel.parent(treeIdx).row() == 0);

	// Composite widget
	lua_getglobal(L, "compObj");
	LuaCompositeWidget comp(L, -1, [&](std::string_view m, std::string_view) { errMethod = std::string(m); });
	lua_pop(L, 1);
	comp.setBounds(glm::fvec2(0.0f), glm::fvec2(100.0f), BoundsSpecified::All);
	DummyChildWidget child;
	child.setBounds(glm::fvec2(5.0f), glm::fvec2(20.0f), BoundsSpecified::All);
	comp.addChild(&child);
	REQUIRE(comp.onClick(glm::fvec2(10.0f, 10.0f), 1, 1, 1));
	REQUIRE(child.clicked);
	REQUIRE(comp.onClick(glm::fvec2(50.0f, 50.0f), 2, 1, 1));
	REQUIRE(core.evalNumber("return clickLog.x") == Catch::Approx(50.0));
	REQUIRE_FALSE(comp.onClick(glm::fvec2(50.0f, 50.0f), 9, 1, 1));
	REQUIRE(errMethod == "onClick");
	REQUIRE(comp.removeChild(&child));
	REQUIRE(lua_gettop(L) == baseTop);

	comp.releaseDelegate();
	itemModel.releaseDelegate();
	tableModel.releaseDelegate();
	listModel.releaseDelegate();
	moved.release();
}
#endif

#ifdef MH_SCRIPTING_HAS_RUBY
TEST_CASE("Ruby::Delegate, item models, and composite widget survive GC and trap errors",
		  "[scripting][delegate][ruby]")
{
	using namespace Mh::Scripting::Ruby;
	using namespace Lotte::Gui;

	DummyNonPhysFs io;
	Core core(io);

	Delegate empty;
	REQUIRE_FALSE(empty.alive());
	REQUIRE_FALSE(empty.hasMethod("x"));
	empty.release();

	VALUE obj = core.eval(R"rb(
		class TestDel
			attr_accessor :label
			def initialize
				@label = "init"
			end
			def add(a, b)
				a + b
			end
			def bad_num
				"not a number"
			end
			def boom
				raise "ruby kaboom"
			end
			def noop(v)
				@saved = v
			end
			def saved
				@saved
			end
		end
		TestDel.new
	)rb");

	Delegate d(obj);
	Delegate moved(std::move(d));
	REQUIRE_FALSE(d.alive());
	REQUIRE(moved.alive());

	// Stress GC after move to verify heap-stable VALUE root registration.
	rb_gc_start();

	REQUIRE(moved.hasMethod("add"));
	REQUIRE_FALSE(moved.hasMethod("missing"));
	REQUIRE(moved.tryCall<int>("add", 19, 23).value_or(0) == 42);
	REQUIRE_FALSE(moved.tryCall<int>("missing").has_value());
	REQUIRE(moved.callOr<int>("missing", -5) == -5);
	REQUIRE(moved.tryCallVoid("noop", 99));
	REQUIRE(moved.tryCall<int>("saved").value_or(0) == 99);
	REQUIRE_THROWS_AS(moved.tryCall<int>("boom"), std::runtime_error);
	REQUIRE_THROWS_AS(moved.tryCall<int>("bad_num"), std::runtime_error);

	// Hash option bag with lambdas
	VALUE hashModel = core.eval(R"rb(
		items = ["Sword", "Shield"]
		{
			columns: 3,
			rowCount: -> { items.length },
			data: ->(row, col, role, roleName) {
				raise "bad row" if row == 99
				return items[row] if role == 0
				return { text: "boxed" } if role == 1
				return { checkState: 1 } if role == 4
				return [0.1, 0.2, 0.3, 1.0] if role == 6
				return { colour: [0.0, 1.0, 0.0, 1.0] } if role == 7
				return 32 if role == 8
				return true if role == 256
				nil
			},
			setData: ->(row, col, val, role) {
				items[row] = val.to_s
				true
			},
			flags: ->(row, col) {
				row == 0 ? [:selectable, "editable", "enabled"] : :selectable
			},
			headerData: ->(section, orient, role) { "#{orient}:#{section}" }
		}
	)rb");

	std::string errMethod;
	RubyModelCallbacks cbs;
	cbs.onError = [&](std::string_view m, std::string_view) { errMethod = std::string(m); };

	RubyListModel listModel(hashModel, cbs);
	RubyTableModel tableModel(hashModel, 0, cbs);
	rb_gc_start();

	REQUIRE(listModel.rowCount() == 2);
	REQUIRE(tableModel.columnCount() == 3);
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Display).text() == "Sword");
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Decoration).text() == "boxed");
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::CheckState).number() == Catch::Approx(1.0));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Background).colour().b == Catch::Approx(0.3f));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Foreground).colour().g == Catch::Approx(1.0f));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::SizeHint).number() == Catch::Approx(32.0));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::User).number() == Catch::Approx(1.0));
	REQUIRE(listModel.setData(listModel.index(1, 0), ItemData("Bow"), ItemRole::Edit));
	REQUIRE(listModel.data(listModel.index(1, 0), ItemRole::Display).text() == "Bow");
	REQUIRE(hasItemFlag(listModel.flags(listModel.index(0, 0)), ItemFlag::Editable));
	REQUIRE_FALSE(hasItemFlag(listModel.flags(listModel.index(1, 0)), ItemFlag::Editable));
	REQUIRE(listModel.headerData(2, ItemOrientation::Vertical, ItemRole::Display) == "vertical:2");

	ItemIndex trapIdx(99, 0, 0, &listModel);
	REQUIRE_FALSE(listModel.data(trapIdx, ItemRole::Display).isValid());
	REQUIRE(errMethod == "data");

	// Composite widget
	VALUE compVal = core.eval(R"rb(
		{
			onClick: ->(x, y, btn, state, clicks) {
				raise "rb click boom" if btn == 9
				x > 10.0
			}
		}
	)rb");
	RubyCompositeWidget comp(compVal, [&](std::string_view m, std::string_view) { errMethod = std::string(m); });
	comp.setBounds(glm::fvec2(0.0f), glm::fvec2(100.0f), BoundsSpecified::All);
	DummyChildWidget child;
	child.setBounds(glm::fvec2(0.0f), glm::fvec2(10.0f), BoundsSpecified::All);
	comp.addChild(&child);
	REQUIRE(comp.onClick(glm::fvec2(5.0f, 5.0f), 1, 1, 1));
	REQUIRE(child.clicked);
	REQUIRE(comp.onClick(glm::fvec2(50.0f, 50.0f), 1, 1, 1));
	REQUIRE_FALSE(comp.onClick(glm::fvec2(50.0f, 50.0f), 9, 1, 1));
	REQUIRE(errMethod == "onClick");

	comp.releaseDelegate();
	tableModel.releaseDelegate();
	listModel.releaseDelegate();
	moved.release();
}
#endif

#ifdef MH_SCRIPTING_HAS_PYTHON
TEST_CASE("Python::Delegate enforces AuditScope, handles bool vs int, models, and composites",
		  "[scripting][delegate][python]")
{
	using namespace Mh::Scripting::Python;
	using namespace Lotte::Gui;

	DummyNonPhysFs io;
	Core core(io);

	Delegate empty;
	REQUIRE_FALSE(empty.alive());
	REQUIRE_FALSE(empty.hasMethod("foo"));
	empty.release();

	core.eval(R"py(
_saved_box = {"val": None}
def _add(a, b):
    return a + b
def _boom():
    raise ValueError("py kaboom")
def _escape_os():
    import os
    return os.name
def _noop(v):
    _saved_box["val"] = v

del_dict = {
    "add": _add,
    "boom": _boom,
    "escape_os": _escape_os,
    "noop": _noop,
}
)py");

	PyRef objRef(core.evalExpr("del_dict"));
	Delegate d(objRef.get(), &core);
	Delegate moved(std::move(d));
	REQUIRE_FALSE(d.alive());
	REQUIRE(moved.alive());

	REQUIRE(moved.hasMethod("add"));
	REQUIRE_FALSE(moved.hasMethod("missing"));
	REQUIRE(moved.tryCall<int>("add", 12, 30).value_or(0) == 42);
	REQUIRE_FALSE(moved.tryCall<int>("missing").has_value());
	REQUIRE(moved.callOr<int>("missing", -4) == -4);
	REQUIRE(moved.tryCallVoid("noop", 123));
	REQUIRE(core.evalNumber("_saved_box['val']") == Catch::Approx(123.0));
	REQUIRE_THROWS_AS(moved.tryCall<int>("boom"), std::runtime_error);
	// Verify AuditScope stays active inside delegated callbacks!
	REQUIRE_THROWS_AS(moved.tryCall<std::string>("escape_os"), std::runtime_error);

	// Also verify object attribute lookup path (non-dict receiver).
	PyRef attrObj(PyModule_New("test_delegate_obj"));
	PyRef addFn(core.evalExpr("_add"));
	PyObject_SetAttrString(attrObj.get(), "add", addFn.get());
	Delegate objDel(attrObj.get(), &core);
	REQUIRE(objDel.hasMethod("add"));
	REQUIRE_FALSE(objDel.hasMethod("missing"));
	REQUIRE(objDel.tryCall<int>("add", 20, 22).value_or(0) == 42);
	REQUIRE_FALSE(objDel.tryCall<int>("missing").has_value());
	objDel.release();

	// Dict option-bag model
	core.eval(R"py(
_items = ["Sword", "Shield"]
def _data(row, col, role, roleName):
    if row == 99:
        raise RuntimeError("bad row")
    if role == 0:
        return _items[row]
    if role == 1:
        return {"text": "boxed"}
    if role == 4:
        return {"checkState": 2}
    if role == 6:
        return (0.2, 0.4, 0.6, 1.0)
    if role == 7:
        return {"colour": [1.0, 0.5, 0.0, 1.0]}
    if role == 8:
        return 16
    if role == 256:
        return True
    if role == 257:
        return False
    return None

def _set_data(row, col, val, role):
    _items[row] = str(val)
    return True

model_dict = {
    "columns": 2,
    "rowCount": lambda: len(_items),
    "data": _data,
    "setData": _set_data,
    "flags": lambda row, col: ["selectable", "editable", "enabled"] if row == 0 else "selectable",
    "headerData": lambda section, orient, role: f"{orient}:{section}",
}

comp_dict = {
    "onClick": lambda x, y, btn, state, clicks: (_ for _ in ()).throw(RuntimeError("py click")) if btn == 9 else (x > 20.0)
}
)py");

	std::string errMethod;
	PythonModelCallbacks cbs;
	cbs.onError = [&](std::string_view m, std::string_view) { errMethod = std::string(m); };

	PyRef modelRef(core.evalExpr("model_dict"));
	PythonListModel listModel(modelRef.get(), &core, cbs);
	PythonTableModel tableModel(modelRef.get(), 0, &core, cbs);

	REQUIRE(listModel.rowCount() == 2);
	REQUIRE(tableModel.columnCount() == 2);
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Display).text() == "Sword");
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Decoration).text() == "boxed");
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::CheckState).number() == Catch::Approx(2.0));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Background).colour().b == Catch::Approx(0.6f));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Foreground).colour().g == Catch::Approx(0.5f));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::SizeHint).number() == Catch::Approx(16.0));
	// bool vs int discrimination
	const ItemData trueVal = listModel.data(listModel.index(0, 0), ItemRole::User);
	const ItemData falseVal = listModel.data(listModel.index(0, 0), static_cast<ItemRole>(257));
	REQUIRE(trueVal.sortText() == "true");
	REQUIRE(falseVal.sortText() == "false");

	REQUIRE(listModel.setData(listModel.index(0, 0), ItemData("Spear"), ItemRole::Edit));
	REQUIRE(listModel.data(listModel.index(0, 0), ItemRole::Display).text() == "Spear");
	REQUIRE(hasItemFlag(listModel.flags(listModel.index(0, 0)), ItemFlag::Editable));
	REQUIRE_FALSE(hasItemFlag(listModel.flags(listModel.index(1, 0)), ItemFlag::Editable));
	REQUIRE(listModel.headerData(0, ItemOrientation::Horizontal, ItemRole::Display) == "horizontal:0");

	ItemIndex trapIdx(99, 0, 0, &listModel);
	REQUIRE_FALSE(listModel.data(trapIdx, ItemRole::Display).isValid());
	REQUIRE(errMethod == "data");

	// Composite widget
	PyRef compRef(core.evalExpr("comp_dict"));
	PythonCompositeWidget comp(compRef.get(), &core, [&](std::string_view m, std::string_view) { errMethod = std::string(m); });
	comp.setBounds(glm::fvec2(0.0f), glm::fvec2(100.0f), BoundsSpecified::All);
	DummyChildWidget child;
	child.setBounds(glm::fvec2(0.0f), glm::fvec2(15.0f), BoundsSpecified::All);
	comp.addChild(&child);
	REQUIRE(comp.onClick(glm::fvec2(5.0f, 5.0f), 1, 1, 1));
	REQUIRE(child.clicked);
	REQUIRE(comp.onClick(glm::fvec2(50.0f, 50.0f), 1, 1, 1));
	REQUIRE_FALSE(comp.onClick(glm::fvec2(50.0f, 50.0f), 9, 1, 1));
	REQUIRE(errMethod == "onClick");

	comp.releaseDelegate();
	tableModel.releaseDelegate();
	listModel.releaseDelegate();
	moved.release();
}
#endif
