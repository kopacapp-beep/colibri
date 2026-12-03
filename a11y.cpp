// a11y.cpp - the UI Automation provider for the custom controls.
//
// One provider class serves every control: it asks the control for its current
// description on each call (name, role, value, state), so a control never has to
// keep two copies of anything.
#include "a11y.h"

#include <oleauto.h>
#include <uiautomationcore.h>
#include <uiautomationcoreapi.h>

#include <UIAutomationClient.h>   // IInvokeProvider, IToggleProvider, IValueProvider

#include "ui.h"


namespace kopac {

namespace {

// property and pattern ids (UIAutomationClient.h numbers, spelled out so the file
// does not depend on the SDK header being on the include path under another name)
constexpr PROPERTYID kNameProperty = 30005;
constexpr PROPERTYID kAutomationIdProperty = 30011;
constexpr PROPERTYID kClassNameProperty = 30012;
constexpr PROPERTYID kHelpTextProperty = 30013;
constexpr PROPERTYID kControlTypeProperty = 30003;
constexpr PROPERTYID kFrameworkIdProperty = 30024;
constexpr PROPERTYID kHasKeyboardFocusProperty = 30008;
constexpr PROPERTYID kIsKeyboardFocusableProperty = 30009;
constexpr PROPERTYID kIsEnabledProperty = 30010;
constexpr PROPERTYID kIsPasswordProperty = 30019;
constexpr PROPERTYID kIsOffscreenProperty = 30022;
constexpr PROPERTYID kIsSelectedProperty = 30079;
constexpr PROPERTYID kToggleStateProperty = 30086;
constexpr PROPERTYID kValueProperty = 30045;
constexpr PROPERTYID kValueReadOnlyProperty = 30046;

constexpr PATTERNID kInvokePattern = 10000;
constexpr PATTERNID kValuePattern = 10002;
constexpr PATTERNID kSelectionItemPattern = 10010;
constexpr PATTERNID kTogglePattern = 10015;

A11yInfo Describe(HWND hwnd) {
    if (auto* control = reinterpret_cast<CustomControl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
        return control->Describe();
    A11yInfo info;
    wchar_t text[256] = {0};
    if (GetWindowTextW(hwnd, text, 256) > 0) info.name = text;
    return info;
}

class Provider final : public IRawElementProviderSimple,
                       public IRawElementProviderFragment,
                       public IInvokeProvider,
                       public IToggleProvider,
                       public IValueProvider,
                       public ISelectionItemProvider {
public:
    explicit Provider(HWND hwnd) : hwnd_(hwnd) {}

    // ------------------------------------------------------------ IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (riid == IID_IUnknown || riid == IID_IRawElementProviderSimple) {
            *out = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == IID_IRawElementProviderFragment) {
            *out = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == IID_IInvokeProvider) {
            *out = static_cast<IInvokeProvider*>(this);
        } else if (riid == IID_IToggleProvider) {
            *out = static_cast<IToggleProvider*>(this);
        } else if (riid == IID_IValueProvider) {
            *out = static_cast<IValueProvider*>(this);
        } else if (riid == IID_ISelectionItemProvider) {
            *out = static_cast<ISelectionItemProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs_); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG left = InterlockedDecrement(&refs_);
        if (left == 0) delete this;
        return (ULONG)left;
    }

    // ---------------------------------------------------- provider simple
    HRESULT STDMETHODCALLTYPE get_ProviderOptions(ProviderOptions* options) override {
        if (!options) return E_INVALIDARG;
        *options = ProviderOptions_ServerSideProvider;   // in-process: answer directly
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPatternProvider(PATTERNID id, IUnknown** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        const A11yInfo info = Describe(hwnd_);
        const bool wanted = (id == kInvokePattern && info.invoke) ||
                            (id == kTogglePattern && info.toggle) ||
                            (id == kValuePattern && info.value) ||
                            (id == kSelectionItemPattern && info.selectable);
        if (!wanted) return S_OK;
        return QueryInterface(IID_IUnknown, (void**)out);   // this object implements it
    }

    HRESULT STDMETHODCALLTYPE GetPropertyValue(PROPERTYID id, VARIANT* out) override {
        if (!out) return E_INVALIDARG;
        VariantInit(out);
        const A11yInfo info = Describe(hwnd_);
        switch (id) {
            case kNameProperty:
                out->vt = VT_BSTR;
                out->bstrVal = SysAllocString(info.name.c_str());
                return S_OK;
            case kAutomationIdProperty: {
                // stable for the session and unique per control: the class name and handle
                wchar_t cls[64] = {0};
                GetClassNameW(hwnd_, cls, 64);
                const std::wstring id2 = std::wstring(cls) + L"." + std::to_wstring((long long)hwnd_);
                out->vt = VT_BSTR;
                out->bstrVal = SysAllocString(id2.c_str());
                return S_OK;
            }
            case kClassNameProperty: {
                wchar_t cls[64] = {0};
                GetClassNameW(hwnd_, cls, 64);
                out->vt = VT_BSTR;
                out->bstrVal = SysAllocString(cls);
                return S_OK;
            }
            case kControlTypeProperty:
                out->vt = VT_I4;
                out->lVal = (LONG)info.role;
                return S_OK;
            case kFrameworkIdProperty:
                out->vt = VT_BSTR;
                out->bstrVal = SysAllocString(L"Win32");
                return S_OK;
            case kIsEnabledProperty:
                out->vt = VT_BOOL;
                out->boolVal = IsWindowEnabled(hwnd_) ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case kIsKeyboardFocusableProperty:
                out->vt = VT_BOOL;
                out->boolVal = info.focusable && (GetWindowLongW(hwnd_, GWL_STYLE) & WS_TABSTOP)
                                   ? VARIANT_TRUE
                                   : VARIANT_FALSE;
                return S_OK;
            case kHasKeyboardFocusProperty:
                out->vt = VT_BOOL;
                out->boolVal = GetFocus() == hwnd_ ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case kIsOffscreenProperty:
                out->vt = VT_BOOL;
                out->boolVal = IsWindowVisible(hwnd_) ? VARIANT_FALSE : VARIANT_TRUE;
                return S_OK;
            case kIsPasswordProperty:
                out->vt = VT_BOOL;
                out->boolVal = info.password ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case kIsSelectedProperty:
                if (!info.selectable) return S_OK;
                out->vt = VT_BOOL;
                out->boolVal = info.selected ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            case kToggleStateProperty:
                if (!info.toggle) return S_OK;
                out->vt = VT_I4;
                out->lVal = info.toggleOn ? ToggleState_On : ToggleState_Off;
                return S_OK;
            case kValueProperty:
                if (!info.value) return S_OK;
                out->vt = VT_BSTR;
                out->bstrVal = SysAllocString(info.valueText.c_str());
                return S_OK;
            case kValueReadOnlyProperty:
                if (!info.value) return S_OK;
                out->vt = VT_BOOL;
                out->boolVal = info.readOnly ? VARIANT_TRUE : VARIANT_FALSE;
                return S_OK;
            default:
                return S_OK;   // VT_EMPTY: "no opinion", the client uses its default
        }
    }

    HRESULT STDMETHODCALLTYPE get_HostRawElementProvider(IRawElementProviderSimple** out) override {
        if (!out) return E_INVALIDARG;
        return UiaHostProviderFromHwnd(hwnd_, out);
    }

    // -------------------------------------------------- provider fragment
    HRESULT STDMETHODCALLTYPE get_BoundingRectangle(UiaRect* out) override {
        if (!out) return E_INVALIDARG;
        RECT r{};
        if (!GetWindowRect(hwnd_, &r)) return UIA_E_ELEMENTNOTAVAILABLE;
        out->left = r.left;
        out->top = r.top;
        out->width = r.right - r.left;
        out->height = r.bottom - r.top;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_FragmentRoot(IRawElementProviderFragmentRoot** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        IRawElementProviderSimple* host = nullptr;
        if (FAILED(UiaHostProviderFromHwnd(GetParent(hwnd_), &host)) || !host) return S_OK;
        HRESULT hr = host->QueryInterface(IID_IRawElementProviderFragmentRoot, (void**)out);
        host->Release();
        return hr;
    }

    HRESULT STDMETHODCALLTYPE GetEmbeddedFragmentRoots(SAFEARRAY** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetRuntimeId(SAFEARRAY** out) override {
        if (!out) return E_INVALIDARG;
        *out = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!*out) return E_OUTOFMEMORY;
        const int ids[2] = {UiaAppendRuntimeId, (int)(INT_PTR)hwnd_};
        for (long i = 0; i < 2; ++i) SafeArrayPutElement(*out, &i, (void*)&ids[i]);
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Navigate(NavigateDirection direction,
                                       IRawElementProviderFragment** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        if (direction != NavigateDirection_Parent) return S_OK;   // the controls are leaves
        IRawElementProviderSimple* host = nullptr;
        if (FAILED(UiaHostProviderFromHwnd(GetParent(hwnd_), &host)) || !host) return S_OK;
        IRawElementProviderFragment* parent = nullptr;
        host->QueryInterface(IID_IRawElementProviderFragment, (void**)&parent);
        host->Release();
        *out = parent;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFocus() override {
        ::SetFocus(hwnd_);
        return S_OK;
    }

    // ---------------------------------------------------- the patterns
    HRESULT STDMETHODCALLTYPE Invoke() override { return Press(); }

    HRESULT STDMETHODCALLTYPE get_ToggleState(ToggleState* state) override {
        if (!state) return E_INVALIDARG;
        const A11yInfo info = Describe(hwnd_);
        if (!info.toggle) return UIA_E_NOTSUPPORTED;
        *state = info.toggleOn ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Toggle() override { return Press(); }

    HRESULT STDMETHODCALLTYPE SetValue(LPCWSTR value) override {
        const A11yInfo info = Describe(hwnd_);
        if (!info.value || info.readOnly || !value) return UIA_E_NOTSUPPORTED;
        // Type it in the way the user would: the control's own handler decides what
        // a character means (a numeric field refuses letters, a password field
        // keeps its bullets), so UIA cannot set a value the keyboard could not.
        auto* control = reinterpret_cast<CustomControl*>(GetWindowLongPtrW(hwnd_, GWLP_USERDATA));
        if (!control) return UIA_E_ELEMENTNOTAVAILABLE;
        auto* field = dynamic_cast<TextField*>(control);
        if (!field) return UIA_E_NOTSUPPORTED;
        field->SetText(value);
        if (field->Changed) field->Changed(field->GetText());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_Value(BSTR* value) override {
        if (!value) return E_INVALIDARG;
        const A11yInfo info = Describe(hwnd_);
        if (!info.value) return UIA_E_NOTSUPPORTED;
        *value = SysAllocString(info.valueText.c_str());
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE get_IsReadOnly(BOOL* readOnly) override {
        if (!readOnly) return E_INVALIDARG;
        const A11yInfo info = Describe(hwnd_);
        if (!info.value) return UIA_E_NOTSUPPORTED;
        *readOnly = info.readOnly ? TRUE : FALSE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Select() override { return Press(); }
    HRESULT STDMETHODCALLTYPE AddToSelection() override { return UIA_E_NOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE RemoveFromSelection() override { return UIA_E_NOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE get_IsSelected(BOOL* selected) override {
        if (!selected) return E_INVALIDARG;
        const A11yInfo info = Describe(hwnd_);
        if (!info.selectable) return UIA_E_NOTSUPPORTED;
        *selected = info.selected ? TRUE : FALSE;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE get_SelectionContainer(IRawElementProviderSimple** out) override {
        if (!out) return E_INVALIDARG;
        *out = nullptr;
        return S_OK;
    }

private:
    // What a press means to this control: the same message a mouse click sends.
    HRESULT Press() {
        if (!IsWindowEnabled(hwnd_)) return UIA_E_ELEMENTNOTAVAILABLE;
        PostMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
        PostMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(4, 4));
        return S_OK;
    }

    LONG refs_ = 1;
    HWND hwnd_ = nullptr;
};

}  // namespace

LRESULT HandleA11yGetObject(HWND hwnd, WPARAM wParam, LPARAM lParam) {
    if ((LONG)lParam != UiaRootObjectId) return 0;
    auto* provider = new Provider(hwnd);
    const LRESULT result = UiaReturnRawElementProvider(hwnd, wParam, lParam, provider);
    provider->Release();
    return result;
}

void NotifyA11yFocus(HWND gained, HWND lost) {
    if (!UiaClientsAreListening()) return;
    if (lost) {
        auto* provider = new Provider(lost);
        UiaRaiseAutomationEvent(provider, UIA_AutomationFocusChangedEventId);
        provider->Release();
    }
    if (gained) {
        auto* provider = new Provider(gained);
        UiaRaiseAutomationEvent(provider, UIA_AutomationFocusChangedEventId);
        provider->Release();
    }
}

}  // namespace kopac
