#include "Lotte/Gui/Core/LteUiSound.hpp"
#include "Lotte/Gui/Controls/LteAbstractSlider.hpp"
#include "Lotte/Gui/Controls/LteButton.hpp"
#include "Lotte/Gui/Controls/LteComboBox.hpp"
#include "Lotte/Gui/Controls/LteDialog.hpp"
#include "Lotte/Gui/Controls/LteErrorProvider.hpp"
#include "Lotte/Gui/Controls/LteListBox.hpp"
#include "Lotte/Gui/Controls/LteTabber.hpp"
#include "Lotte/Gui/Controls/LteWindowFrame.hpp"
#include "Lotte/Gui/Core/LteWidget.hpp"
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <algorithm>

namespace Lotte {
namespace Gui {

namespace {

template <typename Connection>
std::shared_ptr<void> holdConnection(Connection connection)
{
	return std::make_shared<Connection>(std::move(connection));
}

} // namespace

UiSoundRouter::UiSoundRouter()
{
	minIntervals_.fill(0.0f);
	elapsed_.fill(1.0e6f);
	minIntervals_[static_cast<std::size_t>(ThemeSoundRole::Hover)] = 0.04f;
	minIntervals_[static_cast<std::size_t>(ThemeSoundRole::SliderTick)] = 0.04f;
}

UiSoundRouter::~UiSoundRouter() = default;

void UiSoundRouter::setMinimumInterval(ThemeSoundRole role, float seconds) noexcept
{
	const std::size_t index = static_cast<std::size_t>(role);
	if (index < minIntervals_.size()) {
		minIntervals_[index] = std::max(0.0f, seconds);
	}
}

float UiSoundRouter::minimumInterval(ThemeSoundRole role) const noexcept
{
	const std::size_t index = static_cast<std::size_t>(role);
	return index < minIntervals_.size() ? minIntervals_[index] : 0.0f;
}

void UiSoundRouter::advance(float deltaSeconds) noexcept
{
	if (deltaSeconds <= 0.0f) {
		return;
	}
	for (float& timer : elapsed_) {
		timer = std::min(timer + deltaSeconds, 1.0e6f);
	}
}

bool UiSoundRouter::emit(ThemeSoundRole role, const Widget* source)
{
	const std::size_t index = static_cast<std::size_t>(role);
	if (muted_ || !sink_ || index >= minIntervals_.size()) {
		return false;
	}
	if (elapsed_[index] < minIntervals_[index]) {
		return false;
	}
	elapsed_[index] = 0.0f;
	UiSoundEvent event;
	event.role = role;
	if (activeTheme_ != nullptr) {
		event.cueId = std::string(activeTheme_->soundCue(role));
	}
	event.source = source;
	sink_(event);
	return true;
}

void UiSoundRouter::attach(Widget& widget)
{
	const void* key = &widget;
	if (connections_.find(key) == connections_.end()) {
		std::vector<std::shared_ptr<void>> list;
		Widget* widgetPtr = &widget;

		list.push_back(holdConnection(Elv::Util::ScopedConnection<Widget*, WidgetState, WidgetState>(
			widget.stateChanged.connect([this, widgetPtr](Widget*, WidgetState oldState, WidgetState newState) {
				const WidgetState hoverBit = static_cast<WidgetState>(WidgetStateFlag::InMouseFocus);
				const WidgetState enabledBit = static_cast<WidgetState>(WidgetStateFlag::Enabled);
				if ((newState & enabledBit) != 0u
					&& (oldState & hoverBit) == 0u
					&& (newState & hoverBit) != 0u) {
					emit(ThemeSoundRole::Hover, widgetPtr);
				}
			}))));

		if (auto* button = dynamic_cast<AbstractButton*>(&widget)) {
			list.push_back(holdConnection(Elv::Util::ScopedConnection<AbstractButton*>(
				button->clicked.connect([this, button](AbstractButton*) {
					emit(button->isCheckable() ? ThemeSoundRole::Toggle : ThemeSoundRole::Click, button);
				}))));
		}
		if (auto* slider = dynamic_cast<AbstractSlider*>(&widget)) {
			list.push_back(holdConnection(Elv::Util::ScopedConnection<float>(
				slider->valueChanged.connect([this, slider](float) {
					emit(ThemeSoundRole::SliderTick, slider);
				}))));
		}
		if (auto* tabber = dynamic_cast<Tabber*>(&widget)) {
			list.push_back(holdConnection(Elv::Util::ScopedConnection<Tabber*, int>(
				tabber->currentChanged.connect([this, tabber](Tabber*, int) {
					emit(ThemeSoundRole::TabSwitch, tabber);
				}))));
		}
		if (auto* combo = dynamic_cast<ComboBox*>(&widget)) {
			list.push_back(holdConnection(Elv::Util::ScopedConnection<ComboBox*, int>(
				combo->currentChanged.connect([this, combo](ComboBox*, int) {
					emit(ThemeSoundRole::Click, combo);
				}))));
		}
		if (auto* listBox = dynamic_cast<ListBox*>(&widget)) {
			list.push_back(holdConnection(Elv::Util::ScopedConnection<int>(
				listBox->activated.connect([this, listBox](int) {
					emit(ThemeSoundRole::Confirm, listBox);
				}))));
		}
		if (auto* window = dynamic_cast<WindowFrame*>(&widget)) {
			list.push_back(holdConnection(Elv::Util::ScopedConnection<WindowFrame*>(
				window->closeRequested.connect([this, window](WindowFrame*) {
					emit(ThemeSoundRole::WindowClose, window);
				}))));
		}
		if (auto* dialog = dynamic_cast<Dialog*>(&widget)) {
			list.push_back(holdConnection(Elv::Util::ScopedConnection<Dialog*, int>(
				dialog->finished.connect([this, dialog](Dialog*, int result) {
					emit(result == Dialog::Accepted ? ThemeSoundRole::Confirm : ThemeSoundRole::Cancel, dialog);
				}))));
		}

		connections_.emplace(key, std::move(list));
	}

	widget.iterateOverChildren([this](Renderable& child) {
		if (auto* childWidget = dynamic_cast<Widget*>(&child)) {
			attach(*childWidget);
		}
	});
}

void UiSoundRouter::attachErrorProvider(ErrorProvider& provider)
{
	const void* key = &provider;
	if (connections_.find(key) != connections_.end()) {
		return;
	}
	std::vector<std::shared_ptr<void>> list;
	list.push_back(holdConnection(Elv::Util::ScopedConnection<Widget*, bool>(
		provider.errorChanged.connect([this](Widget* source, bool hasError) {
			if (hasError) {
				emit(ThemeSoundRole::Error, source);
			}
		}))));
	connections_.emplace(key, std::move(list));
}

void UiSoundRouter::detach(const void* source)
{
	if (source == nullptr) {
		return;
	}
	connections_.erase(source);
}

void UiSoundRouter::clear()
{
	connections_.clear();
}

} // namespace Gui
} // namespace Lotte
