#include <Sepha/Access/SphAtSpiDbus.hpp>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef MH_SEPHA_HAS_DBUS
#include <dbus/dbus.h>
#endif

namespace Sph {

#ifdef MH_SEPHA_HAS_DBUS
namespace {

std::string takeError(DBusError& error)
{
	std::string message = dbus_error_is_set(&error) && error.message != nullptr
		? error.message : "D-Bus connection failed";
	dbus_error_free(&error);
	return message;
}

void appendServicePath(DBusMessageIter* iter, const std::string& busName, std::uint64_t id)
{
	DBusMessageIter entry;
	dbus_message_iter_open_container(iter, DBUS_TYPE_STRUCT, nullptr, &entry);
	const char* name = busName.c_str();
	dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
	const std::string path = atSpiObjectPath(id);
	const char* pathText = path.c_str();
	dbus_message_iter_append_basic(&entry, DBUS_TYPE_OBJECT_PATH, &pathText);
	dbus_message_iter_close_container(iter, &entry);
}

std::vector<std::string> interfacesFor(const AtSpiNode& node)
{
	std::vector<std::string> result { AtSpiAccessibleInterface, AtSpiComponentInterface };
	if (!node.actions.empty())
		result.push_back(AtSpiActionInterface);
	if (!node.value.empty() || node.role == AtSpiRole::Slider || node.role == AtSpiRole::ScrollBar
			|| node.role == AtSpiRole::ProgressBar)
		result.push_back(AtSpiValueInterface);
	if (node.role == AtSpiRole::Text || node.role == AtSpiRole::ComboBox)
		result.push_back(AtSpiTextInterface);
	if (node.role == AtSpiRole::List || node.role == AtSpiRole::Tree
			|| node.role == AtSpiRole::Table || node.role == AtSpiRole::PageTabList)
		result.push_back(AtSpiSelectionInterface);
	return result;
}

} // namespace

struct DbusAtSpiTransport::Impl {
	DBusConnection* connection = nullptr;
	bool privateSession = false;
	std::string busName;
	AtSpiTree tree;
	std::unordered_map<std::string, std::uint64_t> pathToId;
	std::vector<std::string> registeredPaths;
	std::function<bool(std::uint64_t, std::string_view)> actionHandler;
	DBusObjectPathVTable vtable {};

	static DBusHandlerResult handleMessage(DBusConnection* connection, DBusMessage* message,
void* userData)
	{
		auto* self = static_cast<Impl*>(userData);
		if (self == nullptr || connection == nullptr || message == nullptr)
			return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
		const char* interface = dbus_message_get_interface(message);
		const char* member = dbus_message_get_member(message);
		const char* path = dbus_message_get_path(message);
		if (interface == nullptr || member == nullptr || path == nullptr)
			return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
		if (std::strcmp(interface, DBUS_INTERFACE_INTROSPECTABLE) == 0
				&& std::strcmp(member, "Introspect") == 0) {
			const char* xml = "<node>"
				"<interface name='org.a11y.atspi.Accessible'>"
				"<method name='GetChildCount'><arg type='i' direction='out'/></method>"
				"<method name='GetChildAtIndex'><arg type='i' direction='in'/><arg type='(so)' direction='out'/></method>"
				"<method name='GetRole'><arg type='u' direction='out'/></method>"
				"<method name='GetRoleName'><arg type='s' direction='out'/></method>"
				"<method name='GetName'><arg type='s' direction='out'/></method>"
				"<method name='GetDescription'><arg type='s' direction='out'/></method>"
				"<method name='GetState'><arg type='au' direction='out'/></method>"
				"<method name='GetInterfaces'><arg type='as' direction='out'/></method>"
				"<method name='GetParent'><arg type='(so)' direction='out'/></method>"
				"<method name='GetIndexInParent'><arg type='i' direction='out'/></method>"
				"</interface>"
				"<interface name='org.a11y.atspi.Action'>"
				"<method name='GetActions'><arg type='a(ss)' direction='out'/></method>"
				"<method name='DoAction'><arg type='i' direction='in'/><arg type='b' direction='out'/></method>"
				"</interface>"
				"</node>";
			DBusMessage* reply = dbus_message_new_method_return(message);
			const char* text = xml;
			dbus_message_append_args(reply, DBUS_TYPE_STRING, &text, DBUS_TYPE_INVALID);
			dbus_connection_send(connection, reply, nullptr);
			dbus_connection_flush(connection);
			dbus_message_unref(reply);
			return DBUS_HANDLER_RESULT_HANDLED;
		}
		const auto found = self->pathToId.find(path);
		const AtSpiNode* node = found == self->pathToId.end() ? nullptr : self->tree.find(found->second);
		DBusMessage* reply = nullptr;
		if (node == nullptr) {
			reply = dbus_message_new_error(message, DBUS_ERROR_UNKNOWN_OBJECT, "unknown accessible");
		} else if (std::strcmp(interface, "org.a11y.atspi.Accessible") == 0) {
			if (std::strcmp(member, "GetChildCount") == 0) {
				reply = dbus_message_new_method_return(message);
				const dbus_int32_t count = static_cast<dbus_int32_t>(node->children.size());
				dbus_message_append_args(reply, DBUS_TYPE_INT32, &count, DBUS_TYPE_INVALID);
			} else if (std::strcmp(member, "GetChildAtIndex") == 0) {
				dbus_int32_t index = 0;
				dbus_message_get_args(message, nullptr, DBUS_TYPE_INT32, &index, DBUS_TYPE_INVALID);
				if (index < 0 || static_cast<std::size_t>(index) >= node->children.size()) {
					reply = dbus_message_new_error(message, DBUS_ERROR_INVALID_ARGS, "child index out of range");
				} else {
					reply = dbus_message_new_method_return(message);
					DBusMessageIter iter;
					dbus_message_iter_init_append(reply, &iter);
					appendServicePath(&iter, self->busName, node->children[static_cast<std::size_t>(index)]);
				}
			} else if (std::strcmp(member, "GetRole") == 0) {
				reply = dbus_message_new_method_return(message);
				const dbus_uint32_t role = atSpiRoleId(node->role);
				dbus_message_append_args(reply, DBUS_TYPE_UINT32, &role, DBUS_TYPE_INVALID);
			} else if (std::strcmp(member, "GetRoleName") == 0) {
				reply = dbus_message_new_method_return(message);
				const char* role = atSpiRoleName(node->role);
				dbus_message_append_args(reply, DBUS_TYPE_STRING, &role, DBUS_TYPE_INVALID);
			} else if (std::strcmp(member, "GetName") == 0) {
				reply = dbus_message_new_method_return(message);
				const char* name = node->name.c_str();
				dbus_message_append_args(reply, DBUS_TYPE_STRING, &name, DBUS_TYPE_INVALID);
			} else if (std::strcmp(member, "GetDescription") == 0) {
				reply = dbus_message_new_method_return(message);
				const char* description = node->description.c_str();
				dbus_message_append_args(reply, DBUS_TYPE_STRING, &description, DBUS_TYPE_INVALID);
			} else if (std::strcmp(member, "GetState") == 0) {
				reply = dbus_message_new_method_return(message);
				DBusMessageIter iter;
				dbus_message_iter_init_append(reply, &iter);
				DBusMessageIter array;
				dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "u", &array);
				const dbus_uint32_t low = static_cast<dbus_uint32_t>(node->states & 0xffffffffu);
				const dbus_uint32_t high = static_cast<dbus_uint32_t>(node->states >> 32);
				dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32, &low);
				dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32, &high);
				dbus_message_iter_close_container(&iter, &array);
			} else if (std::strcmp(member, "GetInterfaces") == 0) {
				reply = dbus_message_new_method_return(message);
				DBusMessageIter iter;
				dbus_message_iter_init_append(reply, &iter);
				DBusMessageIter array;
				dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "s", &array);
				const std::vector<std::string> interfaces = interfacesFor(*node);
				for (const std::string& entry : interfaces) {
					const char* text = entry.c_str();
					dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING, &text);
				}
				dbus_message_iter_close_container(&iter, &array);
			} else if (std::strcmp(member, "GetParent") == 0) {
				reply = dbus_message_new_method_return(message);
				DBusMessageIter iter;
				dbus_message_iter_init_append(reply, &iter);
				appendServicePath(&iter, self->busName, node->parent);
			} else if (std::strcmp(member, "GetIndexInParent") == 0) {
				reply = dbus_message_new_method_return(message);
				dbus_int32_t index = -1;
				if (node->parent != 0) {
					const AtSpiNode* parent = self->tree.find(node->parent);
					if (parent != nullptr) {
						for (std::size_t child = 0; child < parent->children.size(); ++child)
							if (parent->children[child] == node->id)
								index = static_cast<dbus_int32_t>(child);
					}
				}
				dbus_message_append_args(reply, DBUS_TYPE_INT32, &index, DBUS_TYPE_INVALID);
			}
		} else if (std::strcmp(interface, "org.a11y.atspi.Action") == 0) {
			if (std::strcmp(member, "GetActions") == 0) {
				reply = dbus_message_new_method_return(message);
				DBusMessageIter iter;
				dbus_message_iter_init_append(reply, &iter);
				DBusMessageIter array;
				dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "(ss)", &array);
				for (const std::string& action : node->actions) {
					DBusMessageIter entry;
					dbus_message_iter_open_container(&array, DBUS_TYPE_STRUCT, nullptr, &entry);
					const char* name = action.c_str();
					const char* description = "";
					dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &name);
					dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &description);
					dbus_message_iter_close_container(&array, &entry);
				}
				dbus_message_iter_close_container(&iter, &array);
			} else if (std::strcmp(member, "DoAction") == 0) {
				dbus_int32_t index = 0;
				dbus_message_get_args(message, nullptr, DBUS_TYPE_INT32, &index, DBUS_TYPE_INVALID);
				const bool valid = index >= 0 && static_cast<std::size_t>(index) < node->actions.size()
					&& self->actionHandler && self->actionHandler(node->id,
						node->actions[static_cast<std::size_t>(index)]);
				reply = dbus_message_new_method_return(message);
				const dbus_bool_t performed = valid ? TRUE : FALSE;
				dbus_message_append_args(reply, DBUS_TYPE_BOOLEAN, &performed, DBUS_TYPE_INVALID);
			}
		}
		if (reply == nullptr)
			reply = dbus_message_new_error(message, DBUS_ERROR_UNKNOWN_METHOD, "unsupported method");
		dbus_connection_send(connection, reply, nullptr);
		dbus_connection_flush(connection);
		dbus_message_unref(reply);
		return DBUS_HANDLER_RESULT_HANDLED;
	}
};
#else
struct DbusAtSpiTransport::Impl {};
#endif

bool dbusAtSpiSupported() noexcept
{
#ifdef MH_SEPHA_HAS_DBUS
	return true;
#else
	return false;
#endif
}

DbusAtSpiTransport::DbusAtSpiTransport() : impl_(std::make_unique<Impl>()) {}
DbusAtSpiTransport::~DbusAtSpiTransport()
{
	disconnect();
}

bool DbusAtSpiTransport::connect(std::string& error)
{
#ifdef MH_SEPHA_HAS_DBUS
	if (impl_->connection != nullptr)
		return true;
	DBusError dbusError;
	dbus_error_init(&dbusError);
	const char* address = std::getenv("AT_SPI_BUS_ADDRESS");
	if (address != nullptr && *address != '\0') {
		impl_->connection = dbus_connection_open_private(address, &dbusError);
		if (impl_->connection == nullptr) {
			error = takeError(dbusError);
			return false;
		}
		if (!dbus_bus_register(impl_->connection, &dbusError)) {
			error = takeError(dbusError);
			dbus_connection_close(impl_->connection);
			dbus_connection_unref(impl_->connection);
			impl_->connection = nullptr;
			return false;
		}
		impl_->privateSession = true;
	} else {
		impl_->connection = dbus_bus_get_private(DBUS_BUS_SESSION, &dbusError);
		if (impl_->connection == nullptr) {
			error = takeError(dbusError);
			return false;
		}
		dbus_connection_set_exit_on_disconnect(impl_->connection, FALSE);
		impl_->privateSession = true;
	}
	dbus_connection_set_exit_on_disconnect(impl_->connection, FALSE);
	const char* unique = dbus_bus_get_unique_name(impl_->connection);
	impl_->busName = unique != nullptr ? unique : "";
	impl_->vtable.message_function = &Impl::handleMessage;
	impl_->vtable.unregister_function = nullptr;
	return true;
#else
	error = "D-Bus support was not built";
	return false;
#endif
}

void DbusAtSpiTransport::disconnect()
{
#ifdef MH_SEPHA_HAS_DBUS
	if (impl_ == nullptr || impl_->connection == nullptr)
		return;
	for (const std::string& path : impl_->registeredPaths)
		dbus_connection_unregister_object_path(impl_->connection, path.c_str());
	impl_->registeredPaths.clear();
	impl_->pathToId.clear();
	dbus_connection_flush(impl_->connection);
	if (impl_->privateSession) {
		dbus_connection_close(impl_->connection);
		impl_->privateSession = false;
	}
	dbus_connection_unref(impl_->connection);
	impl_->connection = nullptr;
	impl_->busName.clear();
#endif
}

bool DbusAtSpiTransport::isConnected() const noexcept
{
#ifdef MH_SEPHA_HAS_DBUS
	return impl_ != nullptr && impl_->connection != nullptr;
#else
	return false;
#endif
}

bool DbusAtSpiTransport::publish(const AtSpiTree& tree)
{
#ifdef MH_SEPHA_HAS_DBUS
	if (!isConnected() || impl_ == nullptr)
		return false;
	impl_->tree = tree;
	std::unordered_map<std::string, std::uint64_t> wanted;
	for (const AtSpiNode& node : tree.nodes) {
		const std::string path = node.id == tree.root ? atSpiObjectPath(0) : atSpiObjectPath(node.id);
		wanted[path] = node.id;
	}
	for (const std::string& oldPath : impl_->registeredPaths) {
		if (wanted.find(oldPath) == wanted.end()) {
			dbus_connection_unregister_object_path(impl_->connection, oldPath.c_str());
			impl_->pathToId.erase(oldPath);
		}
	}
	impl_->registeredPaths.clear();
	for (const auto& entry : wanted) {
		if (impl_->pathToId.find(entry.first) == impl_->pathToId.end())
			dbus_connection_register_object_path(impl_->connection, entry.first.c_str(),
				&impl_->vtable, impl_.get());
		impl_->pathToId[entry.first] = entry.second;
		impl_->registeredPaths.push_back(entry.first);
	}
	dbus_connection_flush(impl_->connection);
	return true;
#else
	(void)tree;
	return false;
#endif
}

void DbusAtSpiTransport::emit(const AtSpiEvent& event)
{
#ifdef MH_SEPHA_HAS_DBUS
	if (!isConnected() || impl_ == nullptr)
		return;
	std::uint64_t nodeId = event.node;
	if (nodeId == 0 && !impl_->tree.nodes.empty())
		nodeId = impl_->tree.root != 0 ? impl_->tree.root : impl_->tree.nodes.front().id;
	const std::string path = nodeId == impl_->tree.root ? atSpiObjectPath(0) : atSpiObjectPath(nodeId);
	const char* interface = "org.a11y.atspi.Event.Object";
	const char* member = "PropertyChange";
	switch (event.kind) {
		case AtSpiEvent::Kind::StateChanged: member = "StateChanged"; break;
		case AtSpiEvent::Kind::ChildrenChanged: member = "ChildrenChanged"; break;
		case AtSpiEvent::Kind::Focus: interface = "org.a11y.atspi.Event.Focus"; member = "Focus"; break;
		case AtSpiEvent::Kind::Announcement: member = "Announcement"; break;
		case AtSpiEvent::Kind::NodeChanged: case AtSpiEvent::Kind::PropertyChanged:
		case AtSpiEvent::Kind::TreeChanged: break;
	}
	DBusMessage* signal = dbus_message_new_signal(path.c_str(), interface, member);
	if (signal == nullptr)
		return;
	DBusMessageIter iter;
	dbus_message_iter_init_append(signal, &iter);
	const char* detail = event.detail.c_str();
	const dbus_int32_t zero = 0;
	DBusMessageIter properties;
	dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &detail);
	dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &zero);
	dbus_message_iter_append_basic(&iter, DBUS_TYPE_INT32, &zero);
	dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &properties);
	dbus_message_iter_close_container(&iter, &properties);
	dbus_connection_send(impl_->connection, signal, nullptr);
	dbus_connection_flush(impl_->connection);
	dbus_message_unref(signal);
#else
	(void)event;
#endif
}

void DbusAtSpiTransport::setActionHandler(std::function<bool(std::uint64_t, std::string_view)> handler)
{
#ifdef MH_SEPHA_HAS_DBUS
	if (impl_ != nullptr)
		impl_->actionHandler = std::move(handler);
#else
	(void)handler;
#endif
}

} // namespace Sph
