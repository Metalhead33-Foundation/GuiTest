/**
 * @file GuiMotionAndSoundTests.cpp
 * @brief Tier 2 tests for easing, damped springs, trailing deltas, TweenManager and UiSoundRouter.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteDialog.hpp>
#include <Lotte/Gui/Controls/LteErrorProvider.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <Lotte/Gui/Controls/LteTabber.hpp>
#include <Lotte/Gui/Controls/LteWindowFrame.hpp>
#include <Lotte/Gui/Core/LteThemeColorScheme.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Gui/Core/LteTween.hpp>
#include <Lotte/Gui/Core/LteUiSound.hpp>
#include <ThemeJson.hpp>
#include <array>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Minimal widget for exercising Widget tween helpers. */
class AnimWidget final : public Widget {
public:
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override { return false; }
	void render(GuiRenderer&) override {}
	void iterateOverChildren(const ChildIterator&) override {}
	void iterateOverChildren(const ConstChildIterator&) const override {}
	void timedUpdate(float) override {}
};

} // namespace

TEST_CASE("All easing functions hit exact endpoints and characteristic curves", "[gui][tween]")
{
	constexpr std::array<EasingFunction, 13> all = {
		EasingFunction::Linear, EasingFunction::QuadIn, EasingFunction::QuadOut,
		EasingFunction::QuadInOut, EasingFunction::CubicIn, EasingFunction::CubicOut,
		EasingFunction::CubicInOut, EasingFunction::ExpoIn, EasingFunction::ExpoOut,
		EasingFunction::ExpoInOut, EasingFunction::BackOut, EasingFunction::BackInOut,
		EasingFunction::BounceOut
	};
	for (EasingFunction fn : all) {
		CHECK(evaluateEasing(fn, -0.5f) == Catch::Approx(0.0f));
		CHECK(evaluateEasing(fn, 0.0f) == Catch::Approx(0.0f));
		CHECK(evaluateEasing(fn, 1.0f) == Catch::Approx(1.0f));
		CHECK(evaluateEasing(fn, 1.5f) == Catch::Approx(1.0f));
	}
	CHECK(evaluateEasing(EasingFunction::Linear, 0.5f) == Catch::Approx(0.5f));
	CHECK(evaluateEasing(EasingFunction::CubicInOut, 0.5f) == Catch::Approx(0.5f));
	CHECK(evaluateEasing(EasingFunction::BackOut, 0.7f) > 1.0f);
	CHECK(evaluateEasing(EasingFunction::QuadOut, 0.5f) > 0.5f);
	CHECK(evaluateEasing(EasingFunction::QuadIn, 0.5f) < 0.5f);
}

TEST_CASE("SpringState converges cleanly even with large frame deltas", "[gui][tween]")
{
	SpringParams params = SpringParams::criticallyDamped(4.0f);
	SpringState state;
	state.value = 0.0f;
	state.target = 100.0f;

	CHECK(state.advance(0.1f, params));
	CHECK(state.value > 0.0f);
	CHECK(state.value < 105.0f);

	bool moving = true;
	for (int i = 0; i < 60 && moving; ++i) {
		moving = state.advance(0.05f, params);
	}
	CHECK_FALSE(moving);
	CHECK(state.value == Catch::Approx(100.0f));
	CHECK(state.velocity == Catch::Approx(0.0f));
}

TEST_CASE("TrailingDeltaValue holds on drop, drains steadily, and snaps up on increase", "[gui][tween]")
{
	TrailingDeltaValue bar;
	bar.holdSeconds = 0.3f;
	bar.drainSpeed = 50.0f;
	bar.setImmediate(100.0f);

	bar.setValue(40.0f);
	CHECK(bar.current == Catch::Approx(40.0f));
	CHECK(bar.trailing == Catch::Approx(100.0f));

	// During hold, trailing remains steady.
	CHECK(bar.advance(0.2f));
	CHECK(bar.trailing == Catch::Approx(100.0f));

	// Past hold, drain starts.
	CHECK(bar.advance(0.1f));
	CHECK(bar.advance(0.5f));
	CHECK(bar.trailing == Catch::Approx(75.0f));

	// Increasing value raises trailing immediately without lagging behind.
	bar.setValue(90.0f);
	CHECK(bar.trailing == Catch::Approx(90.0f));
	CHECK_FALSE(bar.advance(0.1f));
}

TEST_CASE("TweenManager animates widgets, retargets mid-flight and handles callbacks safely", "[gui][tween]")
{
	TweenManager tweens;
	AnimWidget widget;
	widget.setOpacity(1.0f);

	const TweenHandle first = tweens.animateOpacity(widget, 0.0f, { 1.0f, 0.0f, EasingFunction::Linear });
	CHECK(tweens.isActive(first));
	tweens.advance(0.25f);
	CHECK(widget.opacity() == Catch::Approx(0.75f));

	// Retargeting mid-flight cancels the old tween and starts from the live 0.75 value.
	const TweenHandle second = tweens.animateOpacity(widget, 1.0f, { 0.5f, 0.0f, EasingFunction::Linear });
	CHECK_FALSE(tweens.isActive(first));
	CHECK(tweens.isActive(second));
	tweens.advance(0.25f);
	CHECK(widget.opacity() == Catch::Approx(0.875f));
	tweens.advance(0.25f);
	CHECK(widget.opacity() == Catch::Approx(1.0f));
	CHECK(tweens.activeCount() == 0u);

	// Transform + tint helpers and chained completion callback.
	bool chained = false;
	TweenOptions opts;
	opts.duration = 0.2f;
	opts.delay = 0.1f;
	opts.easing = EasingFunction::Linear;
	opts.onComplete = [&]() {
		chained = true;
		tweens.animateRotation(widget, 1.5f, { 0.2f, 0.0f, EasingFunction::Linear });
	};
	tweens.animateScale(widget, glm::fvec2(2.0f, 3.0f), opts);
	tweens.animateTint(widget, glm::fvec4(0.5f, 0.5f, 1.0f, 1.0f), { 0.2f, 0.0f, EasingFunction::Linear });
	tweens.animateTranslation(widget, glm::fvec2(10.0f, 20.0f), { 0.2f, 0.0f, EasingFunction::Linear });

	tweens.advance(0.05f); // still inside delay for scale
	CHECK(widget.transform().scale == glm::fvec2(1.0f, 1.0f));
	tweens.advance(0.3f);
	CHECK(chained);
	CHECK(widget.transform().scale.x == Catch::Approx(2.0f));
	CHECK(widget.transform().scale.y == Catch::Approx(3.0f));
	CHECK(widget.transform().translation.x == Catch::Approx(10.0f));
	CHECK(tweens.activeCount() == 1u); // chained rotation tween
	tweens.advance(0.2f);
	CHECK(widget.transform().rotationRadians == Catch::Approx(1.5f));
	CHECK(tweens.activeCount() == 0u);

	// PingPong loop with repeatCount = 2 ends back at origin.
	float value = -1.0f;
	TweenOptions pingPong;
	pingPong.duration = 0.5f;
	pingPong.loopMode = TweenLoopMode::PingPong;
	pingPong.repeatCount = 2;
	pingPong.easing = EasingFunction::Linear;
	tweens.tweenScalar(&value, 0.0f, 10.0f, [&](float v) { value = v; }, pingPong);
	tweens.advance(0.75f);
	CHECK(value == Catch::Approx(5.0f));
	tweens.advance(0.3f);
	CHECK(value == Catch::Approx(0.0f));
	CHECK(tweens.activeCount() == 0u);

	// Spring widget helper.
	tweens.springScale(widget, glm::fvec2(1.0f, 1.0f), SpringParams::criticallyDamped(6.0f));
	for (int i = 0; i < 40; ++i) {
		tweens.advance(0.05f);
	}
	CHECK(widget.transform().scale.x == Catch::Approx(1.0f));
	CHECK(widget.transform().scale.y == Catch::Approx(1.0f));
	CHECK(tweens.activeCount() == 0u);
}

TEST_CASE("ThemeSoundRole round-trips, parses from JSON and propagates through AppearanceTheme", "[gui][sound][theme]")
{
	for (std::size_t i = 0; i < ThemeSoundRoleCount; ++i) {
		const auto role = static_cast<ThemeSoundRole>(i);
		const char* name = themeSoundRoleName(role);
		REQUIRE(name[0] != '\0');
		ThemeSoundRole parsed = ThemeSoundRole::Count;
		REQUIRE(parseThemeSoundRole(name, parsed));
		CHECK(parsed == role);
	}

	const std::string jsonText = R"({
		"name": "SoundTest",
		"sounds": {
			"hover": "/audio/hover.ogg",
			"click": "/audio/click.ogg",
			"item_drop": "/audio/drop.ogg"
		}
	})";
	const Sandbox::ThemeParseResult parsed = Sandbox::parseThemeJson(jsonText);
	CHECK(parsed.ok);
	CHECK(parsed.definition.findSound(ThemeSoundRole::Hover) == "/audio/hover.ogg");
	CHECK(parsed.definition.findSound(ThemeSoundRole::Click) == "/audio/click.ogg");
	CHECK(parsed.definition.findSound(ThemeSoundRole::ItemDrop) == "/audio/drop.ogg");

	DefinitionTheme base(parsed.definition);
	AppearanceTheme wrapped(base, ThemeAppearance {});
	CHECK(wrapped.soundCue(ThemeSoundRole::Hover) == "/audio/hover.ogg");
	CHECK(wrapped.soundCue(ThemeSoundRole::Click) == "/audio/click.ogg");
	CHECK(wrapped.soundCue(ThemeSoundRole::Cancel).empty());
}

TEST_CASE("UiSoundRouter dispatches debounced semantic cues and respects mute/detach", "[gui][sound]")
{
	ThemeDefinition def;
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::Hover)] = "sfx_hover";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::Click)] = "sfx_click";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::Toggle)] = "sfx_toggle";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::SliderTick)] = "sfx_tick";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::TabSwitch)] = "sfx_tab";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::Confirm)] = "sfx_confirm";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::Cancel)] = "sfx_cancel";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::WindowClose)] = "sfx_close";
	def.sounds[static_cast<std::size_t>(ThemeSoundRole::Error)] = "sfx_error";
	DefinitionTheme theme(def);

	std::vector<UiSoundEvent> events;
	UiSoundRouter router;
	router.setTheme(&theme);
	router.setSink([&events](const UiSoundEvent& ev) { events.push_back(ev); });
	router.setMinimumInterval(ThemeSoundRole::SliderTick, 0.05f);

	Button button;
	button.caption().setText("OK");
	button.setPosition(glm::fvec2(0.0f), glm::fvec2(100.0f, 30.0f));
	Button check;
	check.caption().setText("Toggle");
	check.setCheckable(true);
	check.setPosition(glm::fvec2(0.0f), glm::fvec2(100.0f, 30.0f));
	Slider slider;
	slider.setRange(0.0f, 100.0f);
	Tabber tabber;
	tabber.addTab("A");
	tabber.addTab("B");
	WindowFrame window;
	Dialog dialog;
	ErrorProvider errors;

	router.attach(button);
	router.attach(check);
	router.attach(slider);
	router.attach(tabber);
	router.attach(window);
	router.attach(dialog);
	router.attachErrorProvider(errors);

	// Hover + Click.
	button.setFlag(true, WidgetStateFlag::InMouseFocus);
	REQUIRE(events.size() == 1u);
	CHECK(events.back().role == ThemeSoundRole::Hover);
	CHECK(events.back().cueId == "sfx_hover");

	button.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1);
	button.onClick(glm::fvec2(10.0f, 10.0f), 0, 0, 1);
	CHECK(events.back().role == ThemeSoundRole::Click);
	CHECK(events.back().cueId == "sfx_click");

	// Toggle.
	check.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1);
	check.onClick(glm::fvec2(10.0f, 10.0f), 0, 0, 1);
	CHECK(events.back().role == ThemeSoundRole::Toggle);

	// SliderTick debounced until cooldown elapses.
	slider.setValue(10.0f);
	const std::size_t afterFirstTick = events.size();
	CHECK(events.back().role == ThemeSoundRole::SliderTick);
	slider.setValue(20.0f);
	CHECK(events.size() == afterFirstTick);
	router.advance(0.06f);
	slider.setValue(30.0f);
	CHECK(events.size() == afterFirstTick + 1u);

	// TabSwitch, WindowClose, Dialog Confirm/Cancel, Error.
	tabber.setCurrentIndex(1);
	CHECK(events.back().role == ThemeSoundRole::TabSwitch);
	window.closeRequested.emit(&window);
	CHECK(events.back().role == ThemeSoundRole::WindowClose);
	dialog.finished.emit(&dialog, Dialog::Accepted);
	CHECK(events.back().role == ThemeSoundRole::Confirm);
	dialog.finished.emit(&dialog, 0);
	CHECK(events.back().role == ThemeSoundRole::Cancel);
	errors.setError(button, "bad input");
	CHECK(events.back().role == ThemeSoundRole::Error);

	// Mute suppresses emissions.
	const std::size_t beforeMute = events.size();
	router.setMuted(true);
	CHECK_FALSE(router.emit(ThemeSoundRole::Click));
	CHECK(events.size() == beforeMute);
	router.setMuted(false);

	// Detach disconnects widget hooks.
	router.detach(&button);
	button.onClick(glm::fvec2(10.0f, 10.0f), 0, 1, 1);
	button.onClick(glm::fvec2(10.0f, 10.0f), 0, 0, 1);
	CHECK(events.size() == beforeMute);
}
