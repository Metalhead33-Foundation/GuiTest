#include "PythonDelegate.hpp"

#include <stdexcept>
#include <string>
#include <utility>

namespace Mh::Scripting::Python {

Delegate::Delegate(PyObject* target, Core* core)
{
	ensurePythonInitialized();
	if (target != nullptr && target != Py_None) {
		Py_INCREF(target);
		target_ = target;
		core_ = (core != nullptr) ? core : Core::activeAuditCore();
	}
}

Delegate::~Delegate() noexcept
{
	release();
}

Delegate::Delegate(Delegate&& other) noexcept
	: target_(std::exchange(other.target_, nullptr))
	, core_(std::exchange(other.core_, nullptr))
{
}

Delegate& Delegate::operator=(Delegate&& other) noexcept
{
	if (this != &other) {
		release();
		target_ = std::exchange(other.target_, nullptr);
		core_ = std::exchange(other.core_, nullptr);
	}
	return *this;
}

void Delegate::release() noexcept
{
	PyObject* obj = std::exchange(target_, nullptr);
	core_ = nullptr;
	Py_XDECREF(obj);
}

PyObject* Delegate::lookupMember(const char* name, bool& exists) const
{
	exists = false;
	if (!alive() || name == nullptr) {
		return nullptr;
	}
	if (PyDict_Check(target_)) {
		PyObject* borrowed = PyDict_GetItemString(target_, name);
		if (borrowed == nullptr) {
			return nullptr;
		}
		Py_INCREF(borrowed);
		exists = true;
		return borrowed;
	}
	PyObject* attr = PyObject_GetAttrString(target_, name);
	if (attr == nullptr) {
		if (PyErr_ExceptionMatches(PyExc_AttributeError)) {
			PyErr_Clear();
			return nullptr;
		}
		throw std::runtime_error(takePythonErrorString());
	}
	exists = true;
	return attr;
}

bool Delegate::hasMethod(const char* name) const
{
	if (!alive() || name == nullptr) {
		return false;
	}
	AuditScope audit(core_);
	bool exists = false;
	PyRef member(lookupMember(name, exists));
	return exists && member && PyCallable_Check(member.get()) != 0;
}

bool Delegate::call(const char* name, PyObject* const* args, Py_ssize_t nargs,
					PyObject** result, bool* found) const
{
	if (!alive() || name == nullptr) {
		if (found != nullptr) *found = false;
		if (result != nullptr) *result = nullptr;
		return false;
	}
	AuditScope audit(core_);
	bool exists = false;
	PyRef fn(lookupMember(name, exists));
	if (!exists || !fn || PyCallable_Check(fn.get()) == 0) {
		if (found != nullptr) *found = false;
		if (result != nullptr) *result = nullptr;
		return false;
	}
	if (found != nullptr) *found = true;

	PyObject* ret = PyObject_Vectorcall(
		fn.get(),
		args,
		nargs > 0 ? static_cast<std::size_t>(nargs) : 0u,
		nullptr);
	if (ret == nullptr) {
		throw std::runtime_error(std::string("Python delegate '") + name + "': " + takePythonErrorString());
	}
	if (result != nullptr) {
		*result = ret;
	} else {
		Py_DECREF(ret);
	}
	return true;
}

bool Delegate::get(const char* name, PyObject** result) const
{
	if (!alive() || name == nullptr) {
		if (result != nullptr) *result = nullptr;
		return false;
	}
	AuditScope audit(core_);
	bool exists = false;
	PyRef member(lookupMember(name, exists));
	if (!exists || !member || member.get() == Py_None) {
		if (result != nullptr) *result = nullptr;
		return false;
	}
	if (result != nullptr) {
		*result = member.release();
	}
	return true;
}

void Delegate::set(const char* name, PyObject* value) const
{
	if (!alive() || name == nullptr || value == nullptr) {
		return;
	}
	AuditScope audit(core_);
	if (PyDict_Check(target_)) {
		if (PyDict_SetItemString(target_, name, value) < 0) {
			throw std::runtime_error(takePythonErrorString());
		}
		return;
	}
	if (PyObject_SetAttrString(target_, name, value) < 0) {
		throw std::runtime_error(takePythonErrorString());
	}
}

std::string Delegate::stringOf(PyObject* value) const
{
	if (value == nullptr) {
		return {};
	}
	AuditScope audit(core_);
	PyRef str(PyObject_Str(value));
	if (!str) {
		throw std::runtime_error(takePythonErrorString());
	}
	Py_ssize_t len = 0;
	const char* s = PyUnicode_AsUTF8AndSize(str.get(), &len);
	if (s == nullptr) {
		throw std::runtime_error(takePythonErrorString());
	}
	return std::string(s, static_cast<std::size_t>(len));
}

} // namespace Mh::Scripting::Python
