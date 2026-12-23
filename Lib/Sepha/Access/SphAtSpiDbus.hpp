#ifndef SPHATSPIDBUS_HPP
#define SPHATSPIDBUS_HPP
/**
 * @file SphAtSpiDbus.hpp
 * @brief libdbus AT-SPI transport: connects to the accessibility bus, publishes object paths
 *        and emits AT-SPI events. When libdbus is absent the class still compiles and reports
 *        that the bus backend was not built.
 */
#include <Sepha/Access/SphAtSpi.hpp>
#include <memory>

namespace Sph {

/// @brief True when Sepha was built with libdbus support (`MH_SEPHA_HAS_DBUS`).
[[nodiscard]] MH_SEPHA_API bool dbusAtSpiSupported() noexcept;

/** @brief D-Bus implementation of @ref AtSpiTransport. */
class MH_SEPHA_API DbusAtSpiTransport final : public AtSpiTransport {
public:
	DbusAtSpiTransport();
	~DbusAtSpiTransport() override;
	DbusAtSpiTransport(const DbusAtSpiTransport&) = delete;
	DbusAtSpiTransport& operator=(const DbusAtSpiTransport&) = delete;
	bool connect(std::string& error) override;
	void disconnect() override;
	[[nodiscard]] bool isConnected() const noexcept override;
	bool publish(const AtSpiTree& tree) override;
	void emit(const AtSpiEvent& event) override;
	void setActionHandler(std::function<bool(std::uint64_t, std::string_view)> handler) override;
private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace Sph
#endif // SPHATSPIDBUS_HPP
