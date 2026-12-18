#include "SphWin32Drag.hpp"
#include <windows.h>
#include <ole2.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace Sph {
namespace {

std::wstring wideFromUtf8Drag(std::string_view text)
{
	if (text.empty())
		return {};
	const int count = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
		nullptr, 0);
	if (count <= 0)
		return {};
	std::wstring result(static_cast<std::size_t>(count), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), result.data(), count);
	return result;
}

UINT formatIdForEntry(const std::string& format)
{
	if (format == ClipboardFormatText)
		return CF_UNICODETEXT;
	if (format == ClipboardFormatPng)
		return RegisterClipboardFormatA("PNG");
	return RegisterClipboardFormatA(format.c_str());
}

class FormatEnumerator final : public IEnumFORMATETC {
public:
	explicit FormatEnumerator(std::vector<FORMATETC> formats) : formats_(std::move(formats)) {}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
	{
		if (object == nullptr)
			return E_POINTER;
		if (riid == IID_IUnknown || riid == IID_IEnumFORMATETC) {
			*object = this;
			AddRef();
			return S_OK;
		}
		*object = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const ULONG remaining = --references_;
		if (remaining == 0)
			delete this;
		return remaining;
	}
	HRESULT STDMETHODCALLTYPE Next(ULONG count, FORMATETC* out, ULONG* fetched) override
	{
		ULONG done = 0;
		while (done < count && index_ < formats_.size()) {
			if (out != nullptr)
				out[done] = formats_[index_];
			++done;
			++index_;
		}
		if (fetched != nullptr)
			*fetched = done;
		return done == count ? S_OK : S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE Skip(ULONG count) override
	{
		index_ += static_cast<std::size_t>(count);
		if (index_ > formats_.size())
			index_ = formats_.size();
		return index_ < formats_.size() ? S_OK : S_FALSE;
	}
	HRESULT STDMETHODCALLTYPE Reset() override { index_ = 0; return S_OK; }
	HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** out) override
	{
		if (out == nullptr)
			return E_POINTER;
		auto* copy = new FormatEnumerator(formats_);
		copy->index_ = index_;
		*out = copy;
		return S_OK;
	}
private:
	std::vector<FORMATETC> formats_;
	std::size_t index_ = 0;
	ULONG references_ = 1;
};

class DataObject final : public IDataObject {
public:
	explicit DataObject(const ClipboardPayload& payload) : payload_(payload)
	{
		for (std::size_t index = 0; index < payload_.entries.size(); ++index) {
			FORMATETC format {};
			format.cfFormat = formatIdForEntry(payload_.entries[index].format);
			format.dwAspect = DVASPECT_CONTENT;
			format.lindex = -1;
			format.tymed = TYMED_HGLOBAL;
			formats_.push_back(format);
		}
	}
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
	{
		if (object == nullptr)
			return E_POINTER;
		if (riid == IID_IUnknown || riid == IID_IDataObject) {
			*object = static_cast<IDataObject*>(this);
			AddRef();
			return S_OK;
		}
		*object = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const ULONG remaining = --references_;
		if (remaining == 0)
			delete this;
		return remaining;
	}
	HRESULT STDMETHODCALLTYPE GetData(FORMATETC* format, STGMEDIUM* medium) override
	{
		if (format == nullptr || medium == nullptr)
			return E_POINTER;
		const std::size_t index = findEntry(format->cfFormat);
		if (index == payload_.entries.size() || (format->tymed & TYMED_HGLOBAL) == 0)
			return DV_E_FORMATETC;
		const ClipboardPayload::Entry& entry = payload_.entries[index];
		HGLOBAL memory = nullptr;
		if (format->cfFormat == CF_UNICODETEXT) {
			const std::string text = clipboardStringFromBytes(entry.data);
			const std::wstring wide = wideFromUtf8Drag(text);
			const SIZE_T bytes = (wide.size() + 1u) * sizeof(wchar_t);
			memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
			if (memory == nullptr)
				return E_OUTOFMEMORY;
			auto* data = static_cast<wchar_t*>(GlobalLock(memory));
			if (data != nullptr) {
				std::memcpy(data, wide.data(), wide.size() * sizeof(wchar_t));
				data[wide.size()] = L'\0';
				GlobalUnlock(memory);
			}
		} else {
			memory = GlobalAlloc(GMEM_MOVEABLE, entry.data.size());
			if (memory == nullptr)
				return E_OUTOFMEMORY;
			void* data = GlobalLock(memory);
			if (data != nullptr && !entry.data.empty()) {
				std::memcpy(data, entry.data.data(), entry.data.size());
				GlobalUnlock(memory);
			}
		}
		medium->tymed = TYMED_HGLOBAL;
		medium->hGlobal = memory;
		medium->pUnkForRelease = nullptr;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* format) override
	{
		if (format == nullptr)
			return E_POINTER;
		if (format->lindex != -1 || format->dwAspect != DVASPECT_CONTENT
				|| (format->tymed & TYMED_HGLOBAL) == 0)
			return DV_E_FORMATETC;
		return findEntry(format->cfFormat) < payload_.entries.size() ? S_OK : DV_E_FORMATETC;
	}
	HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC* input, FORMATETC* output) override
	{
		if (output == nullptr)
			return E_POINTER;
		*output = input != nullptr ? *input : FORMATETC {};
		output->ptd = nullptr;
		return DATA_S_SAMEFORMATETC;
	}
	HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD direction, IEnumFORMATETC** out) override
	{
		if (direction != DATADIR_GET)
			return E_NOTIMPL;
		if (out == nullptr)
			return E_POINTER;
		*out = new FormatEnumerator(formats_);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override
	{
		return OLE_E_ADVISENOTSUPPORTED;
	}
	HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
	HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }
private:
	std::size_t findEntry(UINT format) const
	{
		for (std::size_t index = 0; index < payload_.entries.size(); ++index)
			if (formatIdForEntry(payload_.entries[index].format) == format)
				return index;
		return payload_.entries.size();
	}
	ClipboardPayload payload_;
	std::vector<FORMATETC> formats_;
	ULONG references_ = 1;
};

class DropSource final : public IDropSource {
public:
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override
	{
		if (object == nullptr)
			return E_POINTER;
		if (riid == IID_IUnknown || riid == IID_IDropSource) {
			*object = static_cast<IDropSource*>(this);
			AddRef();
			return S_OK;
		}
		*object = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
	ULONG STDMETHODCALLTYPE Release() override
	{
		const ULONG remaining = --references_;
		if (remaining == 0)
			delete this;
		return remaining;
	}
	HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL escapePressed, DWORD keyState) override
	{
		if (escapePressed)
			return DRAGDROP_S_CANCEL;
		if ((keyState & MK_LBUTTON) == 0)
			return DRAGDROP_S_DROP;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override { return DRAGDROP_S_USEDEFAULTCURSORS; }
private:
	ULONG references_ = 1;
};

} // namespace

bool win32BeginDrag(void* ownerHwnd, const ClipboardPayload& payload, std::uint8_t allowedEffects)
{
	const HRESULT oleResult = OleInitialize(nullptr);
	const bool initialized = oleResult == S_OK || oleResult == S_FALSE;
	if (!initialized && oleResult != RPC_E_CHANGED_MODE)
		return false;
	auto* dataObject = new DataObject(payload);
	auto* dropSource = new DropSource();
	DWORD effects = 0;
	if ((allowedEffects & 1u) != 0)
		effects |= DROPEFFECT_COPY;
	if ((allowedEffects & 2u) != 0)
		effects |= DROPEFFECT_MOVE;
	if ((allowedEffects & 4u) != 0)
		effects |= DROPEFFECT_LINK;
	if (effects == 0)
		effects = DROPEFFECT_COPY;
	DWORD resultEffect = DROPEFFECT_NONE;
	DoDragDrop(static_cast<HWND>(ownerHwnd), dataObject, dropSource, effects, &resultEffect);
	dropSource->Release();
	dataObject->Release();
	if (initialized)
		OleUninitialize();
	return resultEffect != DROPEFFECT_NONE;
}

} // namespace Sph
