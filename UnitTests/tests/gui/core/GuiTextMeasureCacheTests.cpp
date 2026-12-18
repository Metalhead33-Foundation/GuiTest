/**
 * @file GuiTextMeasureCacheTests.cpp
 * @brief `TextMeasureCache`: the key, the bounded eviction and installing it on a label.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteTextMeasureCache.hpp>
#include <glm/glm.hpp>
#include <string>

namespace {

using namespace Lotte::Gui;

/** @brief A measurer that counts calls and returns a deterministic size. */
struct CountingMeasure {
	int calls = 0;
	Lotte::Text::TextAttributes lastStyle;

	TextMeasurer callback()
	{
		return [this](const std::string& text, const Lotte::Text::TextAttributes& attributes) {
			++calls;
			lastStyle = attributes;
			return glm::fvec2(float(text.size()) * attributes.size * 0.5f, attributes.size);
		};
	}
};

} // namespace

TEST_CASE("The text measure cache answers repeated measurements without the host",
		"[gui][layout][measure]")
{
	CountingMeasure host;
	TextMeasureCache cache(host.callback(), 8);
	Lotte::Text::TextAttributes style;
	style.size = 16.0f;

	const glm::fvec2 first = cache.measure("Hello", style);
	CHECK(host.calls == 1);
	CHECK(cache.misses() == 1);
	CHECK(cache.hits() == 0);
	const glm::fvec2 second = cache.measure("Hello", style);
	CHECK(host.calls == 1);
	CHECK(cache.hits() == 1);
	CHECK(second == first);
	CHECK(cache.size() == 1);
	CHECK(cache.capacity() == 8);

	// A different text is a different answer.
	cache.measure("Hello!", style);
	CHECK(host.calls == 2);
	CHECK(cache.misses() == 2);
}

TEST_CASE("The measure cache key follows the metrics, not the paint",
		"[gui][layout][measure]")
{
	CountingMeasure host;
	TextMeasureCache cache(host.callback(), 8);
	Lotte::Text::TextAttributes style;
	style.size = 16.0f;
	style.familyName = "serif";
	style.weight = Lotte::Text::FontWeight::Normal;
	cache.measure("Label", style);

	// Recolouring or underlining a caption does not change how much room it needs.
	Lotte::Text::TextAttributes painted = style;
	painted.colour = Lotte::Text::Colour(0.2f, 0.5f, 0.9f, 1.0f);
	painted.underline = true;
	painted.strikethrough = true;
	cache.measure("Label", painted);
	CHECK(host.calls == 1);
	CHECK(cache.hits() == 1);

	// Size, family, weight and italic each invalidate the answer.
	Lotte::Text::TextAttributes bigger = style;
	bigger.size = 17.0f;
	cache.measure("Label", bigger);
	CHECK(host.calls == 2);
	Lotte::Text::TextAttributes otherFace = style;
	otherFace.familyName = "sans";
	cache.measure("Label", otherFace);
	CHECK(host.calls == 3);
	Lotte::Text::TextAttributes italic = style;
	italic.italic = true;
	cache.measure("Label", italic);
	CHECK(host.calls == 4);
	Lotte::Text::TextAttributes bold = style;
	bold.weight = Lotte::Text::FontWeight::Bold;
	cache.measure("Label", bold);
	CHECK(host.calls == 5);
	// The legacy bold flag resolves to the same effective weight, so it is the same key.
	Lotte::Text::TextAttributes legacyBold = style;
	legacyBold.bold = true;
	cache.measure("Label", legacyBold);
	CHECK(host.calls == 5);
	CHECK(cache.hits() == 2);
}

TEST_CASE("The measure cache evicts the oldest entry at capacity and can be disabled",
		"[gui][layout][measure]")
{
	CountingMeasure host;
	TextMeasureCache cache(host.callback(), 2);
	Lotte::Text::TextAttributes style;
	style.size = 12.0f;
	cache.measure("one", style);
	cache.measure("two", style);
	cache.measure("three", style);
	CHECK(cache.size() == 2);
	// "one" was the oldest, so it was evicted and has to be measured again.
	const int before = host.calls;
	cache.measure("one", style);
	CHECK(host.calls == before + 1);
	// Inserting "one" evicted the next-oldest entry, "two"; "three" is still remembered.
	const int beforeHit = host.calls;
	cache.measure("three", style);
	CHECK(host.calls == beforeHit);

	// Shrinking the bound trims the oldest entries.
	cache.setCapacity(1);
	CHECK(cache.size() == 1);

	// Capacity zero disables caching entirely.
	TextMeasureCache uncached(host.callback(), 0);
	const int callsBefore = host.calls;
	uncached.measure("one", style);
	uncached.measure("one", style);
	CHECK(host.calls == callsBefore + 2);
	CHECK(uncached.size() == 0);

	// clear() drops the entries and the counters.
	cache.clear();
	CHECK(cache.size() == 0);
	CHECK(cache.hits() == 0);
	CHECK(cache.misses() == 0);
}

TEST_CASE("A cache's measurer can be installed on a label and answers a bare cache with zero",
		"[gui][layout][measure]")
{
	CountingMeasure host;
	TextMeasureCache cache(host.callback(), 8);
	Label label;
	label.setText("Hello");
	Lotte::Text::TextAttributes style;
	style.size = 20.0f;
	label.setAttributes(style);
	label.setTextMeasurer(cache.measurer());
	const glm::fvec2 first = label.preferredSize();
	const glm::fvec2 second = label.preferredSize();
	CHECK(first == second);
	CHECK(host.calls == 1);

	// A host with no fonts gets no guessed size.
	TextMeasureCache empty;
	CHECK(empty.measure("anything", style) == glm::fvec2(0.0f));
	CHECK(empty.misses() == 1);
}
