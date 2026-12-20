/**
 * @file EngineRuntimeTests.cpp
 * @brief Runtime and platform tests: launch options, versioned archives, legacy surface switches,
 *        platform services, legacy material oracle, property model and label editing.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Elvavena/Util/Runtime/ElvLaunchOptions.hpp>
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Haruka/HarukaLib.hpp>
#include <Lotte/Gui/Controls/LteListView.hpp>
#include <Lotte/Gui/Controls/LtePropertyGrid.hpp>
#include <Lotte/Gui/Controls/LteTreeView.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LtePropertyModel.hpp>
#include <Lotte/Material/LteLegacyOracle.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <Sepha/Platform/SphPlatformServices.hpp>
#include <Sepha/Platform/SphAndroidPlatformServices.hpp>
#include <array>
#include <cmath>
#include <cstddef>
#include <sstream>
#include <string>
#include <vector>

namespace {

Lotte::Gui::KeyEvent makeKey(Lotte::Gui::KeyCode code, char32_t character = 0)
{
	Lotte::Gui::KeyEvent event;
	event.code = code;
	event.character = character;
	event.pressed = true;
	return event;
}

std::uint32_t tagValue(const char* four)
{
	return (std::uint32_t(static_cast<unsigned char>(four[0])) << 24)
		| (std::uint32_t(static_cast<unsigned char>(four[1])) << 16)
		| (std::uint32_t(static_cast<unsigned char>(four[2])) << 8)
		| std::uint32_t(static_cast<unsigned char>(four[3]));
}

} // namespace

TEST_CASE("Launch options parse URLs and arguments and layer onto settings", "[runtime][url]")
{
	using namespace Elv::Util;
	const LaunchOptions options = parseUrlOptions("maps/q3dm1?Sv_Cheats=1&name=Bob%20Jones&flag");
	CHECK(options.path == "maps/q3dm1");
	CHECK(options.keys() == std::vector<std::string> { "flag", "name", "sv_cheats" });
	CHECK(options.getInt("sv_cheats") == 1);
	CHECK(options.getString("name") == "Bob Jones");
	CHECK(options.getBool("flag"));
	CHECK_FALSE(options.has("missing"));
	CHECK(options.getInt("missing", 7) == 7);
	CHECK(urlEncode("a b&c") == "a%20b%26c");
	CHECK(urlDecode("a%20b+c") == "a b c");
	const std::string formatted = formatLaunchOptions(options);
	CHECK(formatted == "maps/q3dm1?flag=true&name=Bob%20Jones&sv_cheats=1");
	const LaunchOptions roundTrip = parseUrlOptions(formatted);
	CHECK(roundTrip.getBool("flag"));
	CHECK(roundTrip.getString("name") == "Bob Jones");
	CHECK(roundTrip.getInt("sv_cheats") == 1);
	const std::array<std::string_view, 4> arguments {
		"maps/x", "-cheats", "--max=100", "+volume=0.5" };
	const LaunchOptions parsed = parseLaunchOptions(arguments);
	CHECK(parsed.path == "maps/x");
	CHECK(parsed.getBool("cheats"));
	CHECK(parsed.getInt("max") == 100);
	CHECK(parsed.getFloat("volume") == Catch::Approx(0.5));
	RuntimeSettings settings;
	REQUIRE(settings.declare("sv_cheats", std::int64_t { 0 }));
	REQUIRE(settings.declare("name", std::string {}));
	REQUIRE(settings.declare("flag", false));
	CHECK(applyLaunchOptions(options, settings) == 3u);
	CHECK(settings.getInt("sv_cheats") == 1);
	CHECK(settings.getString("name") == "Bob Jones");
	CHECK(settings.getBool("flag"));
}

TEST_CASE("Versioned archives round-trip fields, dependencies and reject damaged input",
  "[runtime][archive]")
{
	using namespace Elv::Io;
	const std::uint32_t manifestTag = tagValue("MANI");
	const std::uint32_t propTag = tagValue("PROP");
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	VersionedArchiveWriter writer(device, "pkg/level", 2);
	writer.setDependencies({ ArchiveDependency { "base", 3 } });
	CHECK(writer.write("visible", manifestTag, true));
	CHECK(writer.write("count", propTag, std::int64_t { -42 }));
	CHECK(writer.write("scale", propTag, 1.5));
	CHECK(writer.write("title", propTag, std::string("hello")));
	CHECK(writer.write("blob", propTag,
std::vector<std::byte> { std::byte { 1 }, std::byte { 2 }, std::byte { 3 } }));
	CHECK_FALSE(writer.write("visible", manifestTag, false));
	REQUIRE(writer.finish());
	CHECK(writer.status() == ArchiveStatus::Ok);
	CHECK(writer.fieldCount() == 5u);
	std::vector<std::byte> bytes;
	device.yield(bytes);
	REQUIRE(bytes.size() > 16u);

	Euph::Io::MemoryDevice readerDevice(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	VersionedArchiveReader reader(readerDevice);
	REQUIRE(reader.open());
	CHECK(reader.status() == ArchiveStatus::Ok);
	CHECK(reader.packageName() == "pkg/level");
	CHECK(reader.majorVersion() == ArchiveFormatMajor);
	CHECK(reader.minorVersion() == 2u);
	REQUIRE(reader.dependencies().size() == 1u);
	CHECK(reader.dependencies()[0].name == "base");
	CHECK(reader.dependencies()[0].version == 3u);
	CHECK(reader.readBool("visible", manifestTag));
	CHECK(reader.readInt("count", propTag) == -42);
	CHECK(reader.readFloat("scale", propTag) == Catch::Approx(1.5));
	CHECK(reader.readString("title", propTag) == "hello");
	CHECK(reader.readBytes("blob", propTag).size() == 3u);
	CHECK(reader.readInt("missing", propTag, 7) == 7);
	CHECK(reader.find("missing", propTag) == nullptr);
	CHECK(reader.readBool("visible", propTag, true));

	std::vector<std::byte> badMagic = bytes;
	badMagic[0] = std::byte { 0 };
	Euph::Io::MemoryDevice badDevice(Elv::Io::Mode::READ, std::move(badMagic));
	VersionedArchiveReader badReader(badDevice);
	CHECK_FALSE(badReader.open());
	CHECK(badReader.status() == ArchiveStatus::BadMagic);
	std::vector<std::byte> badVersion = bytes;
	badVersion[4] = std::byte { 0 };
	badVersion[5] = std::byte { 99 };
	Euph::Io::MemoryDevice versionDevice(Elv::Io::Mode::READ, std::move(badVersion));
	VersionedArchiveReader versionReader(versionDevice);
	CHECK_FALSE(versionReader.open());
	CHECK(versionReader.status() == ArchiveStatus::UnsupportedVersion);
	bytes.resize(10u);
	Euph::Io::MemoryDevice shortDevice(Elv::Io::Mode::READ, std::move(bytes));
	VersionedArchiveReader shortReader(shortDevice);
	CHECK_FALSE(shortReader.open());
	CHECK(shortReader.status() == ArchiveStatus::Truncated);
}

TEST_CASE("Legacy .lss switches parse at surface and stage scope and round-trip",
  "[surface][legacy]")
{
	const char* text = "textures/test/legacy\n{\n\tsurfaceParm nomipmaps\n\tnopicmip\n"
		"\tentityMergable\n\ttesssize 32\n\t{\n\t\tmap textures/test/a\n"
		"\t\tautosprite2\n\t\tprojectionShadow\n\t\tclampTime\n\t}\n}\n";
	std::istringstream input(text);
	std::vector<Lotte::Material::SurfaceScript> scripts;
	std::vector<Lotte::Material::ScriptDiagnostic> diagnostics;
	REQUIRE(Lotte::Material::parseSurfaceScripts(input, scripts, &diagnostics));
	REQUIRE(scripts.size() == 1u);
	const Lotte::Material::LegacySurfaceOptions& legacy = scripts.front().legacy;
	CHECK(legacy.autoSprite2);
	CHECK(legacy.projectionShadow);
	CHECK(legacy.noMipmaps);
	CHECK(legacy.noPicMip);
	CHECK(legacy.clampTime);
	CHECK(legacy.entityMergable);
	CHECK(legacy.tessSize == 32u);
	CHECK(legacy.any());
	std::ostringstream output;
	Lotte::Material::writeSurfaceScripts(output, scripts);
	std::istringstream reread(output.str());
	std::vector<Lotte::Material::SurfaceScript> parsed;
	REQUIRE(Lotte::Material::parseSurfaceScripts(reread, parsed));
	REQUIRE(parsed.size() == 1u);
	CHECK(parsed.front().legacy == legacy);
	CHECK(Lotte::Material::toMaterial(scripts.front(), 0u).legacy == legacy);
	std::istringstream emptyInput("textures/test/plain\n{\n}\n");
	std::vector<Lotte::Material::SurfaceScript> plain;
	REQUIRE(Lotte::Material::parseSurfaceScripts(emptyInput, plain));
	CHECK_FALSE(plain.front().legacy.any());
}

TEST_CASE("Platform services provide monitors, work areas, tray and native dialogs",
  "[sepha][platform]")
{
	using namespace Sph;
	NullPlatformServices services;
	const std::vector<MonitorInfo> monitors = services.monitors();
	REQUIRE(monitors.size() == 1u);
	CHECK(monitors[0].primary);
	CHECK(monitors[0].size.width == 1920);
	CHECK(monitorForPoint(monitors, Position { 100, 100 }) == &monitors[0]);
	CHECK(monitorForPoint(monitors, Position { 5000, 5000 }) == &monitors[0]);
	const MonitorInfo monitor = monitors[0];
	CHECK(fitsInWorkArea(monitor, Position { 0, 0 }, Extent { 800, 600 }));
	CHECK_FALSE(fitsInWorkArea(monitor, Position { 0, 40 }, Extent { 1920, 1040 }));
	const Position placed = placeInWorkArea(monitor, Extent { 800, 600 }, Position { -100, 2000 });
	CHECK(placed.x == 0);
	CHECK(placed.y == 440);
	const Position inside = placeInWorkArea(monitor, Extent { 800, 600 }, Position { 100, 100 });
	CHECK(inside.x == 100);
	CHECK(inside.y == 100);
	TrayItem item;
	item.id = "status";
	item.tooltip = "old";
	services.updateTrayItem(item);
	item.tooltip = "new";
	services.updateTrayItem(item);
	REQUIRE(services.trayItems().size() == 1u);
	CHECK(services.trayItems()[0].tooltip == "new");
	CHECK(services.removeTrayItem("status"));
	CHECK_FALSE(services.removeTrayItem("status"));
	NativeDialogRequest request;
	request.kind = NativeDialogKind::FileOpen;
	request.title = "Open";
	request.filters = { "Text|*.txt" };
	services.queueDialogResult(NativeDialogResult { true, { "a.txt" }, {}, {}, 0.0f, 0u });
	const NativeDialogResult result = services.showNativeDialog(request);
	CHECK(result.accepted);
	CHECK(result.paths == std::vector<std::string> { "a.txt" });
	REQUIRE(services.dialogRequests().size() == 1u);
	CHECK(services.dialogRequests()[0].title == "Open");
	CHECK_FALSE(services.showNativeDialog(request).accepted);
	PowerStatus power;
	power.source = PowerSource::Battery;
	power.batteryPercent = 0.25f;
	services.setPowerStatus(power);
	CHECK(services.powerStatus().source == PowerSource::Battery);
	CHECK(services.power().batteryPercent == Catch::Approx(0.25f));
	CHECK(monitorForPoint({}, Position { 0, 0 }) == nullptr);
}

TEST_CASE("Legacy oracle matches fog, vertex light, detail and lightmap math",
  "[material][oracle]")
{
	using namespace Lotte::Material;
	LegacyFog fog;
	fog.start = 10.0f;
	fog.end = 20.0f;
	fog.colour = glm::vec3(0.0f, 0.0f, 1.0f);
	CHECK(legacyFogFactor(5.0f, fog) == 0.0f);
	CHECK(legacyFogFactor(15.0f, fog) == Catch::Approx(0.5f));
	CHECK(legacyFogFactor(30.0f, fog) == Catch::Approx(1.0f));
	fog.density = 0.5f;
	CHECK(legacyFogFactor(30.0f, fog) == Catch::Approx(0.5f));
	fog.density = 1.0f;
	const glm::vec3 fogged = legacyFogColour(glm::vec3(1.0f, 0.0f, 0.0f), 30.0f, fog);
	CHECK(fogged.x == Catch::Approx(0.0f));
	CHECK(fogged.z == Catch::Approx(1.0f));
	LegacyLight light;
	light.direction = glm::vec3(0.0f, -1.0f, 0.0f);
	light.colour = glm::vec3(0.5f);
	light.intensity = 1.0f;
	const std::array<LegacyLight, 1> lights { light };
	const glm::vec3 lit = legacyVertexLight(glm::vec3(1.0f), glm::vec3(0.0f, 1.0f, 0.0f), lights,
glm::vec3(0.2f));
	CHECK(lit.x == Catch::Approx(0.7f));
	const glm::vec3 unlit = legacyVertexLight(glm::vec3(1.0f), glm::vec3(0.0f, -1.0f, 0.0f), lights,
glm::vec3(0.2f));
	CHECK(unlit.x == Catch::Approx(0.2f));

	const std::vector<glm::vec3> baseTexels { glm::vec3(1.0f, 0.0f, 0.0f) };
	const std::vector<glm::vec3> detailTexels { glm::vec3(0.0f) };
	const std::vector<glm::vec3> lightmapTexels { glm::vec3(1.0f) };
	const OracleTexture base { 1u, 1u, baseTexels };
	const OracleTexture detail { 1u, 1u, detailTexels };
	const OracleTexture lightmap { 1u, 1u, lightmapTexels };
	std::array<OracleVertex, 3> vertices;
	vertices[0].position = glm::fvec2(0.0f, 0.0f);
	vertices[1].position = glm::fvec2(4.0f, 0.0f);
	vertices[2].position = glm::fvec2(0.0f, 4.0f);
	vertices[0].uv = glm::fvec2(0.0f, 0.0f);
	vertices[1].uv = glm::fvec2(4.0f, 0.0f);
	vertices[2].uv = glm::fvec2(0.0f, 4.0f);
	for (OracleVertex& vertex : vertices) {
		vertex.clipW = 1.0f;
		vertex.cameraDistance = 0.0f;
		vertex.lightmapUv = glm::fvec2(0.5f, 0.5f);
		vertex.colour = glm::vec3(1.0f);
	}
	OracleSettings settings;
	settings.detail.strength = 0.5f;
	settings.detail.scale = 1.0f;
	settings.fog.start = 1000.0f;
	settings.fog.end = 2000.0f;
	settings.sampleDetail = true;
	settings.sampleLightmap = true;
	const std::vector<glm::vec3> image = rasterizeLegacyTriangle(vertices, 4u, 4u, base, detail,
lightmap, settings);
	REQUIRE(image.size() == 16u);
	const glm::vec3 expected = blendDetail(glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f),
settings.detail);
	CHECK(image[1u * 4u + 1u].x == Catch::Approx(expected.x));
	CHECK(image[1u * 4u + 1u].y == Catch::Approx(0.0f));
	CHECK(image[3u * 4u + 3u] == glm::vec3(0.0f));
	OracleSettings fogOnly = settings;
	fogOnly.fog.colour = fog.colour;
	fogOnly.fog.start = 0.0f;
	fogOnly.fog.end = 10.0f;
	for (OracleVertex& vertex : vertices)
		vertex.cameraDistance = 10.0f;
	const std::vector<glm::vec3> foggedImage = rasterizeLegacyTriangle(vertices, 4u, 4u, base,
detail, lightmap, fogOnly);
	CHECK(foggedImage[1u * 4u + 1u].z == Catch::Approx(1.0f));
	CHECK(foggedImage[1u * 4u + 1u].x == Catch::Approx(0.0f));
}

namespace {

struct PropertyFixture {
	bool enabled = false;
	int count = 3;
	std::string title = "hi";
	double scale = 1.5;
	Lotte::Gui::PropertyModel model;

	PropertyFixture()
	{
		using namespace Lotte::Gui;
		PropertyDescriptor enabledD;
		enabledD.name = "enabled";
		enabledD.category = "General";
		enabledD.type = PropertyType::Bool;
		enabledD.getter = [this]() -> PropertyValue { return enabled; };
		enabledD.setter = [this](const PropertyValue& value) {
			const auto* typed = std::get_if<bool>(&value);
			if (typed == nullptr)
				return false;
			enabled = *typed;
			return true;
		};
		model.addProperty(std::move(enabledD));
		PropertyDescriptor countD;
		countD.name = "count";
		countD.category = "General";
		countD.type = PropertyType::Int;
		countD.getter = [this]() -> PropertyValue { return std::int64_t(count); };
		countD.setter = [this](const PropertyValue& value) {
			const auto* typed = std::get_if<std::int64_t>(&value);
			if (typed == nullptr)
				return false;
			count = int(*typed);
			return true;
		};
		model.addProperty(std::move(countD));
		PropertyDescriptor titleD;
		titleD.name = "title";
		titleD.category = "Render";
		titleD.type = PropertyType::String;
		titleD.getter = [this]() -> PropertyValue { return title; };
		model.addProperty(std::move(titleD));
		PropertyDescriptor scaleD;
		scaleD.name = "scale";
		scaleD.category = "Render";
		scaleD.type = PropertyType::Float;
		scaleD.getter = [this]() -> PropertyValue { return scale; };
		scaleD.setter = [this](const PropertyValue& value) {
			const auto* typed = std::get_if<double>(&value);
			if (typed == nullptr)
				return false;
			scale = *typed;
			return true;
		};
		model.addProperty(std::move(scaleD));
	}
};

} // namespace

TEST_CASE("Property model validates descriptors and records changes", "[gui][property]")
{
	using namespace Lotte::Gui;
	PropertyFixture fixture;
	REQUIRE(fixture.model.size() == 4u);
	CHECK(fixture.model.properties()[2].readOnly);
	CHECK(fixture.model.categories() == std::vector<std::string> { "General", "Render" });
	CHECK(fixture.model.orderedIndices() == std::vector<std::size_t> { 1u, 0u, 3u, 2u });
	CHECK(fixture.model.property("missing") == nullptr);
	REQUIRE(fixture.model.value(1).has_value());
	CHECK(std::get<std::int64_t>(*fixture.model.value(1)) == 3);
	PropertyChange change;
	CHECK_FALSE(fixture.model.setValue(1, 5.0));
	CHECK(fixture.model.setValue(1, std::int64_t { 5 }, &change));
	CHECK(fixture.count == 5);
	CHECK(change.name == "count");
	CHECK(std::get<std::int64_t>(change.oldValue) == 3);
	CHECK(std::get<std::int64_t>(change.newValue) == 5);
	CHECK_FALSE(fixture.model.setValue(2, std::string("x")));
	CHECK(fixture.model.setText(1, "12"));
	CHECK(fixture.count == 12);
	CHECK_FALSE(fixture.model.setText(1, "oops"));
	CHECK(fixture.model.setText(3, "2.5"));
	CHECK(fixture.scale == Catch::Approx(2.5));
	CHECK_FALSE(fixture.model.setValue(99, std::int64_t { 1 }));
	PropertyDescriptor duplicate;
	duplicate.name = "count";
	duplicate.getter = [&fixture]() -> PropertyValue { return std::int64_t(fixture.count); };
	CHECK_FALSE(fixture.model.addProperty(std::move(duplicate)));
}

TEST_CASE("Property grid edits values and reports changes", "[gui][property]")
{
	using namespace Lotte::Gui;
	PropertyFixture fixture;
	PropertyGrid grid;
	grid.setModel(&fixture.model);
	CHECK(grid.model() == &fixture.model);
	CHECK(grid.itemCount() == 4u);
	CHECK(grid.propertyAtRow(0) == 1);
	CHECK(grid.propertyAtRow(-1) == -1);
	CHECK(grid.itemText(0) == "count: 3");
	CHECK(grid.itemText(1) == "enabled: false");
	CHECK(grid.itemText(2) == "scale: 1.5");
	CHECK(grid.itemText(3) == "title: hi");
	std::vector<std::size_t> changed;
	grid.propertyChanged.connect([&changed](std::size_t index) { changed.push_back(index); });
	grid.setCurrentIndex(0);
	CHECK(grid.keyPress(makeKey(Lotte::Gui::KeyCode::Enter)));
	CHECK(grid.isEditing());
	CHECK(grid.editText() == "3");
	CHECK(grid.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, '2')));
	CHECK(grid.editText() == "32");
	CHECK(grid.keyPress(makeKey(Lotte::Gui::KeyCode::Enter)));
	CHECK_FALSE(grid.isEditing());
	CHECK(fixture.count == 32);
	REQUIRE(changed.size() == 1u);
	CHECK(changed[0] == 1u);
	CHECK(grid.itemText(0) == "count: 32");
	grid.keyPress(makeKey(Lotte::Gui::KeyCode::Enter));
	grid.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, 'x'));
	CHECK_FALSE(grid.keyPress(makeKey(Lotte::Gui::KeyCode::Enter)));
	CHECK(grid.isEditing());
	CHECK(grid.lastEditError() == "invalid value");
	CHECK(grid.keyPress(makeKey(Lotte::Gui::KeyCode::Escape)));
	CHECK_FALSE(grid.isEditing());
	CHECK(grid.lastEditError().empty());
	grid.setCurrentIndex(1);
	CHECK(grid.keyPress(makeKey(Lotte::Gui::KeyCode::Space)));
	CHECK(fixture.enabled);
	CHECK(grid.itemText(1) == "enabled: true");
	grid.setCurrentIndex(3);
	CHECK(grid.keyPress(makeKey(Lotte::Gui::KeyCode::Enter)));
	CHECK_FALSE(grid.isEditing());
	CHECK_FALSE(grid.beginEdit());
	grid.setModel(nullptr);
	CHECK(grid.itemCount() == 0u);
}

TEST_CASE("List views search incrementally and edit labels in place", "[gui][listview][label]")
{
	using namespace Lotte::Gui;
	ListView view;
	ListViewColumn column;
	column.caption = "Name";
	column.width = 0.0f;
	view.setColumns({ column });
	view.setRows({ { "Alpha" }, { "Beta" }, { "Gamma" } });
	view.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 200.0f));
	view.setLabelEditable(true);
	view.setCurrentIndex(0);
	CHECK(view.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, 'G')));
	CHECK(view.currentIndex() == 2);
	CHECK(view.beginLabelEdit());
	CHECK(view.isEditingLabel());
	CHECK(view.labelEditText() == "Gamma");
	view.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, '!'));
	CHECK(view.labelEditText() == "Gamma!");
	view.keyPress(makeKey(Lotte::Gui::KeyCode::Backspace));
	CHECK(view.labelEditText() == "Gamma");
	view.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, 'X'));
	std::vector<int> edited;
	view.labelEdited.connect([&edited](int row) { edited.push_back(row); });
	CHECK(view.keyPress(makeKey(Lotte::Gui::KeyCode::Enter)));
	CHECK_FALSE(view.isEditingLabel());
	CHECK(view.itemText(2) == "GammaX");
	REQUIRE(edited.size() == 1u);
	CHECK(edited[0] == 2);
	CHECK(view.beginLabelEdit());
	view.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, '?'));
	CHECK(view.keyPress(makeKey(Lotte::Gui::KeyCode::Escape)));
	CHECK_FALSE(view.isEditingLabel());
	CHECK(view.itemText(2) == "GammaX");
}

TEST_CASE("Tree views edit node labels and keep type-ahead", "[gui][treeview][label]")
{
	using namespace Lotte::Gui;
	TreeView tree;
	ListBoxStyle style;
	style.frameWidth = 0.0f;
	style.contentPadding = glm::fvec2(0.0f);
	style.textPadding = 8.0f;
	style.itemHeight = 26.0f;
	style.scrollIndicator = 0.0f;
	tree.setListBoxStyle(style);
	tree.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto rootA = TreeNode::make("Alpha");
	auto rootB = TreeNode::make("Beta");
	tree.setRoots({ rootA, rootB });
	REQUIRE(tree.itemCount() == 2u);
	tree.setLabelEditable(true);
	tree.setCurrentNode(rootB.get());
	CHECK(tree.beginLabelEdit());
	CHECK(tree.isEditingLabel());
	CHECK(tree.labelEditText() == "Beta");
	tree.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, '!'));
	CHECK(tree.labelEditText() == "Beta!");
	tree.keyPress(makeKey(Lotte::Gui::KeyCode::Backspace));
	CHECK(tree.labelEditText() == "Beta");
	std::vector<int> edited;
	tree.labelEdited.connect([&edited](int row) { edited.push_back(row); });
	CHECK(tree.keyPress(makeKey(Lotte::Gui::KeyCode::Enter)));
	CHECK_FALSE(tree.isEditingLabel());
	CHECK(rootB->text == "Beta");
	CHECK(tree.itemText(1) == "Beta");
	REQUIRE(edited.size() == 1u);
	CHECK(edited[0] == 1);
	CHECK(tree.beginLabelEdit());
	tree.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, '?'));
	CHECK(tree.keyPress(makeKey(Lotte::Gui::KeyCode::Escape)));
	CHECK_FALSE(tree.isEditingLabel());
	CHECK(rootB->text == "Beta");
	CHECK(tree.keyPress(makeKey(Lotte::Gui::KeyCode::Unknown, 'A')));
	CHECK(tree.currentNode() == rootA.get());
}

TEST_CASE("createPlatformServices returns an adapter and the Android bridge replays its providers",
  "[sepha][platform][factory]")
{
	using namespace Sph;
	const std::unique_ptr<PlatformServices> services = createPlatformServices();
	REQUIRE(services != nullptr);
	(void)services->powerStatus();
	(void)services->monitors();
	TrayItem item;
	item.id = "platform-tray";
	services->updateTrayItem(item);
	CHECK(services->removeTrayItem("platform-tray"));
	CHECK_FALSE(services->removeTrayItem("platform-tray"));

	AndroidPlatformServices android;
	REQUIRE(android.monitors().size() == 1u);
	CHECK(android.monitors()[0].primary);
	CHECK(android.powerStatus().source == PowerSource::Unknown);
	android.setMonitorProvider([] {
		MonitorInfo monitor;
		monitor.id = "bridge";
		monitor.primary = true;
		monitor.size = Extent { 1280, 720 };
		monitor.workAreaSize = monitor.size;
		return std::vector<MonitorInfo> { monitor };
	});
	android.setPowerProvider([] {
		PowerStatus status;
		status.source = PowerSource::Battery;
		status.batteryPercent = 0.5f;
		status.charging = true;
		return status;
	});
	android.setDialogHandler([](const NativeDialogRequest& request) {
		NativeDialogResult result;
		result.accepted = request.kind == NativeDialogKind::FileOpen;
		result.paths.push_back("picked");
		return result;
	});
	CHECK(android.monitors()[0].id == "bridge");
	CHECK(android.monitors()[0].size.width == 1280);
	CHECK(android.powerStatus().source == PowerSource::Battery);
	CHECK(android.powerStatus().charging);
	NativeDialogRequest request;
	request.kind = NativeDialogKind::FileOpen;
	const NativeDialogResult picked = android.showNativeDialog(request);
	CHECK(picked.accepted);
	REQUIRE(picked.paths.size() == 1u);
	CHECK(picked.paths[0] == "picked");
	request.kind = NativeDialogKind::Message;
	CHECK_FALSE(android.showNativeDialog(request).accepted);
	TrayItem androidItem;
	androidItem.id = "android-tray";
	android.updateTrayItem(androidItem);
	CHECK(android.trayItems().size() == 1u);
	CHECK(android.removeTrayItem("android-tray"));
}
