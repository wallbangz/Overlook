// UI Automation for the settings window: its drawn controls are exposed as UIA elements (toggle
// switches, sliders, combo boxes, edit boxes, buttons, links, page tabs), so Narrator and other
// screen readers can read and change them. The providers live on the window's thread
// (ProviderOptions_UseComThreading) and read the window's state directly.
//
// The tree is Window::UiaTree (settingswindow.cpp): the scope list, a Tab with the page list, the page
// (breadcrumb, title, headings, notes, the preview picture, rows, expanders and link cards), the footer; an open
// drop-down adds a List with its items under its combo. Controls are Elements; everything the window draws
// without a control of its own is a Node. Both look themselves up in a fresh tree on each call, by identity.
#include "settingsui.h"
#include <UIAutomation.h>
#include <memory>
#include <set>
#include <utility>

namespace sw {

class Root;
class Element;
class Node;

// Shared between the window and every provider handed out; the window detaches it on destroy,
// after which providers answer UIA_E_ELEMENTNOTAVAILABLE.
class UiaLink {
public:
    Window* w = nullptr;
    LONG refs = 1;
    Root* root = nullptr;   // owned (one reference)
    std::vector<std::pair<int, Element*>> cache;   // by control id, one reference each
    struct NodeEntry { UiaNode::Type type; int a, b; Node* node; };
    std::vector<NodeEntry> nodes;                  // one reference each
    std::shared_ptr<const std::vector<UiaNode>> frozen;   // --settings-shot: one tree for a whole walk
    void AddRef() { InterlockedIncrement(&refs); }
    void Release() { if (InterlockedDecrement(&refs) == 0) delete this; }
};

namespace {

BSTR Bstr(const std::wstring& s) { return SysAllocStringLen(s.c_str(), (UINT)s.size()); }

std::shared_ptr<const std::vector<UiaNode>> TreeOf(UiaLink* link) {
    if (link->frozen) return link->frozen;
    return std::make_shared<const std::vector<UiaNode>>(link->w->UiaTree());
}

int FindNode(const std::vector<UiaNode>& t, UiaNode::Type type, int a, int b) {
    for (size_t k = 1; k < t.size(); ++k)
        if (t[k].type == type && t[k].a == a && t[k].b == b) return (int)k;
    return -1;
}

}   // namespace

static Element* ElementFor(UiaLink* link, int i);
static Node* NodeFor(UiaLink* link, UiaNode::Type type, int a, int b);
static IRawElementProviderFragment* ProviderFor(UiaLink* link, const std::vector<UiaNode>& t, int k);
static HRESULT NavTree(UiaLink* link, const std::vector<UiaNode>& t, int k, NavigateDirection dir, IRawElementProviderFragment** r);

class Element : public IRawElementProviderSimple, public IRawElementProviderFragment, public IToggleProvider,
                public IRangeValueProvider, public IValueProvider, public IInvokeProvider,
                public IExpandCollapseProvider, public ISelectionItemProvider {
public:
    Element(UiaLink* link, int id) : link_(link), id_(id) { link_->AddRef(); }
    virtual ~Element() { link_->Release(); }

    // The control, or -1 once it (or the window) is gone.
    int Index() const {
        if (!link_->w) return -1;
        const int i = link_->w->CtlIndex(id_);
        return i >= 0 && link_->w->Shown(link_->w->ctls[i]) ? i : -1;
    }
    Kind KindOf() const { const int i = Index(); return i >= 0 ? link_->w->ctls[i].kind : Kind::Button; }
    bool Has(PATTERNID p) const {
        switch (KindOf()) {
        case Kind::NavItem: return p == UIA_SelectionItemPatternId;
        case Kind::Combo: case Kind::EditCombo: return p == UIA_ExpandCollapsePatternId || p == UIA_ValuePatternId;
        case Kind::Toggle: return p == UIA_TogglePatternId;
        case Kind::Slider: return p == UIA_RangeValuePatternId || p == UIA_ValuePatternId;   // (the value as text: "80 %", "Off")
        case Kind::Edit: return p == UIA_ValuePatternId;
        case Kind::Color: case Kind::Button: case Kind::Link: case Kind::Reset: case Kind::Chevron: return p == UIA_InvokePatternId;
        case Kind::Static: return false;
        }
        return false;
    }

    // IUnknown
    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs_); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return r;
    }
    IFACEMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IRawElementProviderSimple)) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (iid == __uuidof(IRawElementProviderFragment)) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (iid == __uuidof(IToggleProvider) && Has(UIA_TogglePatternId)) *out = static_cast<IToggleProvider*>(this);
        else if (iid == __uuidof(IRangeValueProvider) && Has(UIA_RangeValuePatternId)) *out = static_cast<IRangeValueProvider*>(this);
        else if (iid == __uuidof(IValueProvider) && Has(UIA_ValuePatternId)) *out = static_cast<IValueProvider*>(this);
        else if (iid == __uuidof(IInvokeProvider) && Has(UIA_InvokePatternId)) *out = static_cast<IInvokeProvider*>(this);
        else if (iid == __uuidof(IExpandCollapseProvider) && Has(UIA_ExpandCollapsePatternId)) *out = static_cast<IExpandCollapseProvider*>(this);
        else if (iid == __uuidof(ISelectionItemProvider) && Has(UIA_SelectionItemPatternId)) *out = static_cast<ISelectionItemProvider*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    // IRawElementProviderSimple
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* r) override {
        *r = (ProviderOptions)(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID p, IUnknown** r) override {
        *r = nullptr;
        if (Index() < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (Has(p)) { *r = static_cast<IRawElementProviderSimple*>(this); AddRef(); }
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID p, VARIANT* v) override;
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** r) override { *r = nullptr; return S_OK; }

    // IRawElementProviderFragment
    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment** r) override;
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** r) override {
        *r = nullptr;
        if (Index() < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        int ids[2] = { UiaAppendRuntimeId, id_ };
        *r = SafeArrayCreateVector(VT_I4, 0, 2);
        if (!*r) return E_OUTOFMEMORY;
        for (LONG k = 0; k < 2; ++k) SafeArrayPutElement(*r, &k, &ids[k]);
        return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* r) override {
        *r = {};
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (link_->w->Offscreen(i)) return S_OK;
        const RECT rc = link_->w->ScreenRect(i);
        *r = { (double)rc.left, (double)rc.top, (double)(rc.right - rc.left), (double)(rc.bottom - rc.top) };
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP SetFocus() override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        link_->w->UiaFocus(i);
        return S_OK;
    }
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** r) override;

    // IToggleProvider
    IFACEMETHODIMP Toggle() override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!link_->w->ctls[i].enabled) return UIA_E_ELEMENTNOTENABLED;
        link_->w->UiaToggle(i);
        return S_OK;
    }
    IFACEMETHODIMP get_ToggleState(ToggleState* r) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = link_->w->ToggleOn(i) ? ToggleState_On : ToggleState_Off;
        return S_OK;
    }

    // IRangeValueProvider
    IFACEMETHODIMP SetValue(double v) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        const Ctl& c = link_->w->ctls[i];
        if (!c.enabled) return UIA_E_ELEMENTNOTENABLED;
        if (!(v >= link_->w->SliderMin(i) && v <= link_->w->SliderMax(i))) return E_INVALIDARG;   // (so written, it refuses NaN too)
        link_->w->UiaSetRange(i, v);
        return S_OK;
    }
    IFACEMETHODIMP get_Value(double* r) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = link_->w->SliderValue(i);
        return S_OK;
    }
    // (shared by IRangeValueProvider and IValueProvider: a combo's value can be set by its option's name too)
    IFACEMETHODIMP get_IsReadOnly(BOOL* r) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = !link_->w->ctls[i].enabled;
        return S_OK;
    }
    IFACEMETHODIMP get_Maximum(double* r) override { const int i = Index(); if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE; *r = link_->w->SliderMax(i); return S_OK; }
    IFACEMETHODIMP get_Minimum(double* r) override { const int i = Index(); if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE; *r = link_->w->SliderMin(i); return S_OK; }
    IFACEMETHODIMP get_LargeChange(double* r) override { const int i = Index(); if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE; *r = link_->w->ctls[i].big; return S_OK; }
    IFACEMETHODIMP get_SmallChange(double* r) override { const int i = Index(); if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE; *r = link_->w->ctls[i].step; return S_OK; }

    // IValueProvider
    IFACEMETHODIMP SetValue(LPCWSTR v) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!link_->w->ctls[i].enabled) return UIA_E_ELEMENTNOTENABLED;
        return link_->w->UiaSetValue(i, v ? v : L"") ? S_OK : E_INVALIDARG;
    }
    IFACEMETHODIMP get_Value(BSTR* r) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = Bstr(link_->w->ValueText(i));
        return S_OK;
    }

    // IInvokeProvider
    IFACEMETHODIMP Invoke() override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!link_->w->ctls[i].enabled) return UIA_E_ELEMENTNOTENABLED;
        // The colour picker is modal: run it after this call returns, not inside it.
        HWND h = link_->w->hwnd;
        PostMessageW(h, WM_APP + 41, (WPARAM)id_, 0);
        return S_OK;
    }

    // IExpandCollapseProvider (a drop-down list)
    HRESULT SetOpen(bool open) {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!link_->w->ctls[i].enabled) return UIA_E_ELEMENTNOTENABLED;
        link_->w->UiaExpand(i, open);
        return S_OK;
    }
    IFACEMETHODIMP Expand() override { return SetOpen(true); }
    IFACEMETHODIMP Collapse() override { return SetOpen(false); }
    IFACEMETHODIMP get_ExpandCollapseState(ExpandCollapseState* r) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = link_->w->PopupOpenFor(i) ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
        return S_OK;
    }

    // ISelectionItemProvider (the page list)
    IFACEMETHODIMP Select() override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        link_->w->UiaFocus(i, true);
        return S_OK;
    }
    IFACEMETHODIMP AddToSelection() override { return Select(); }
    IFACEMETHODIMP RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }
    IFACEMETHODIMP get_IsSelected(BOOL* r) override {
        const int i = Index();
        if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = link_->w->ctls[i].owner == link_->w->CurrentPage();
        return S_OK;
    }
    IFACEMETHODIMP get_SelectionContainer(IRawElementProviderSimple** r) override;

    int id_;

private:
    UiaLink* link_;
    LONG refs_ = 1;
};

// Groupings the window draws without a control of its own, and an open drop-down's list and items.
class Node : public IRawElementProviderSimple, public IRawElementProviderFragment, public ISelectionProvider,
             public IExpandCollapseProvider, public ISelectionItemProvider, public IScrollItemProvider {
public:
    Node(UiaLink* link, UiaNode::Type type, int a, int b) : link_(link), type_(type), a_(a), b_(b) { link_->AddRef(); }
    virtual ~Node() { link_->Release(); }

    bool Has(PATTERNID p) const {
        switch (type_) {
        case UiaNode::Tab: case UiaNode::PopupList: return p == UIA_SelectionPatternId;
        case UiaNode::Expander: return p == UIA_ExpandCollapsePatternId;
        case UiaNode::PopupItem: return p == UIA_SelectionItemPatternId || p == UIA_ScrollItemPatternId;
        default: return false;
        }
    }
    // The node in a fresh tree (false once it has gone).
    bool Find(std::shared_ptr<const std::vector<UiaNode>>& t, int& k) const {
        if (!link_->w) return false;
        t = TreeOf(link_);
        k = FindNode(*t, type_, a_, b_);
        return k >= 0;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs_); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return r;
    }
    IFACEMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IRawElementProviderSimple)) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (iid == __uuidof(IRawElementProviderFragment)) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (iid == __uuidof(ISelectionProvider) && Has(UIA_SelectionPatternId)) *out = static_cast<ISelectionProvider*>(this);
        else if (iid == __uuidof(IExpandCollapseProvider) && Has(UIA_ExpandCollapsePatternId)) *out = static_cast<IExpandCollapseProvider*>(this);
        else if (iid == __uuidof(ISelectionItemProvider) && Has(UIA_SelectionItemPatternId)) *out = static_cast<ISelectionItemProvider*>(this);
        else if (iid == __uuidof(IScrollItemProvider) && Has(UIA_ScrollItemPatternId)) *out = static_cast<IScrollItemProvider*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* r) override {
        *r = (ProviderOptions)(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID p, IUnknown** r) override {
        *r = nullptr;
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        if (Has(p)) { *r = static_cast<IRawElementProviderSimple*>(this); AddRef(); }
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID p, VARIANT* v) override;
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** r) override { *r = nullptr; return S_OK; }

    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment** r) override {
        *r = nullptr;
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        return NavTree(link_, *t, k, dir, r);
    }
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** r) override {
        *r = nullptr;
        int ids[4] = { UiaAppendRuntimeId, 100000 + (int)type_, a_, b_ };
        *r = SafeArrayCreateVector(VT_I4, 0, 4);
        if (!*r) return E_OUTOFMEMORY;
        for (LONG k = 0; k < 4; ++k) SafeArrayPutElement(*r, &k, &ids[k]);
        return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* r) override {
        *r = {};
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        const RECT& rc = (*t)[k].rc;
        *r = { (double)rc.left, (double)rc.top, (double)(rc.right - rc.left), (double)(rc.bottom - rc.top) };
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP SetFocus() override { return S_OK; }
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** r) override;

    // ISelectionProvider (the page list, an open drop-down's list)
    IFACEMETHODIMP GetSelection(SAFEARRAY** r) override {
        *r = nullptr;
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        std::vector<IRawElementProviderSimple*> sel;
        for (int c : (*t)[k].kids) {
            if (!(*t)[c].selected) continue;
            IRawElementProviderFragment* f = ProviderFor(link_, *t, c);
            IRawElementProviderSimple* s = nullptr;
            if (f && SUCCEEDED(f->QueryInterface(__uuidof(IRawElementProviderSimple), (void**)&s))) sel.push_back(s);
            if (f) f->Release();
        }
        *r = SafeArrayCreateVector(VT_UNKNOWN, 0, (ULONG)sel.size());
        if (!*r) { for (auto* s : sel) s->Release(); return E_OUTOFMEMORY; }
        for (LONG i = 0; i < (LONG)sel.size(); ++i) SafeArrayPutElement(*r, &i, sel[i]);   // (adds its own reference)
        for (auto* s : sel) s->Release();
        return S_OK;
    }
    IFACEMETHODIMP get_CanSelectMultiple(BOOL* r) override { *r = FALSE; return S_OK; }
    IFACEMETHODIMP get_IsSelectionRequired(BOOL* r) override { *r = TRUE; return S_OK; }

    // IExpandCollapseProvider (an expander's card)
    IFACEMETHODIMP Expand() override {
        if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
        link_->w->UiaSetExpanded(a_, true);
        return S_OK;
    }
    IFACEMETHODIMP Collapse() override {
        if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
        link_->w->UiaSetExpanded(a_, false);
        return S_OK;
    }
    IFACEMETHODIMP get_ExpandCollapseState(ExpandCollapseState* r) override {
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = (*t)[k].expanded ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
        return S_OK;
    }

    // ISelectionItemProvider (a drop-down's item)
    IFACEMETHODIMP Select() override {
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        return link_->w->UiaSelectOption(b_) ? S_OK : UIA_E_ELEMENTNOTAVAILABLE;
    }
    IFACEMETHODIMP AddToSelection() override { return Select(); }
    IFACEMETHODIMP RemoveFromSelection() override { return UIA_E_INVALIDOPERATION; }
    IFACEMETHODIMP get_IsSelected(BOOL* r) override {
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        *r = (*t)[k].selected;
        return S_OK;
    }
    IFACEMETHODIMP get_SelectionContainer(IRawElementProviderSimple** r) override {
        *r = nullptr;
        if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
        if (Node* l = NodeFor(link_, UiaNode::PopupList, a_, 0)) { *r = static_cast<IRawElementProviderSimple*>(l); }
        return S_OK;
    }

    // IScrollItemProvider
    IFACEMETHODIMP ScrollIntoView() override {
        std::shared_ptr<const std::vector<UiaNode>> t; int k;
        if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
        link_->w->UiaPopupShow(b_);
        return S_OK;
    }

    UiaNode::Type type_;
    int a_, b_;

private:
    UiaLink* link_;
    LONG refs_ = 1;
};

class Root : public IRawElementProviderSimple, public IRawElementProviderFragment, public IRawElementProviderFragmentRoot {
public:
    explicit Root(UiaLink* link) : link_(link) { link_->AddRef(); }   // the link drops its reference on detach
    virtual ~Root() { link_->Release(); }

    IFACEMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs_); }
    IFACEMETHODIMP_(ULONG) Release() override {
        const LONG r = InterlockedDecrement(&refs_);
        if (r == 0) delete this;
        return r;
    }
    IFACEMETHODIMP QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IRawElementProviderSimple)) *out = static_cast<IRawElementProviderSimple*>(this);
        else if (iid == __uuidof(IRawElementProviderFragment)) *out = static_cast<IRawElementProviderFragment*>(this);
        else if (iid == __uuidof(IRawElementProviderFragmentRoot)) *out = static_cast<IRawElementProviderFragmentRoot*>(this);
        else return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* r) override {
        *r = (ProviderOptions)(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID, IUnknown** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID p, VARIANT* v) override {
        v->vt = VT_EMPTY;
        if (p == UIA_AutomationIdPropertyId) { v->vt = VT_BSTR; v->bstrVal = SysAllocString(L"OverlookSettings"); }
        return S_OK;
    }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** r) override {
        *r = nullptr;
        if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!link_->w->hwnd) return S_OK;   // (--settings-shot walks the tree without a window)
        return UiaHostProviderFromHwnd(link_->w->hwnd, r);
    }
    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment** r) override;
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* r) override { *r = {}; return S_OK; }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** r) override { *r = nullptr; return S_OK; }
    IFACEMETHODIMP SetFocus() override { return S_OK; }
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** r) override { *r = this; AddRef(); return S_OK; }
    IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** r) override;
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment** r) override;

private:
    UiaLink* link_;
    LONG refs_ = 1;
};

// The element for control i, created once and reused (one reference returned to the caller).
static Element* ElementFor(UiaLink* link, int i) {
    if (!link->w || i < 0 || i >= (int)link->w->ctls.size()) return nullptr;
    const int id = link->w->ctls[i].id;
    for (auto& e : link->cache) if (e.first == id) { e.second->AddRef(); return e.second; }
    Element* e = new Element(link, id);
    link->cache.push_back({ id, e });
    e->AddRef();
    return e;
}

static Node* NodeFor(UiaLink* link, UiaNode::Type type, int a, int b) {
    if (!link->w) return nullptr;
    for (auto& e : link->nodes) if (e.type == type && e.a == a && e.b == b) { e.node->AddRef(); return e.node; }
    Node* n = new Node(link, type, a, b);
    link->nodes.push_back({ type, a, b, n });
    n->AddRef();
    return n;
}

// The provider for tree node k, one reference returned.
static IRawElementProviderFragment* ProviderFor(UiaLink* link, const std::vector<UiaNode>& t, int k) {
    if (k < 0 || k >= (int)t.size()) return nullptr;
    if (k == 0) { if (!link->root) return nullptr; link->root->AddRef(); return static_cast<IRawElementProviderFragment*>(link->root); }
    const UiaNode& n = t[k];
    if (n.type == UiaNode::Ctl) return static_cast<IRawElementProviderFragment*>(ElementFor(link, n.ctl));
    return static_cast<IRawElementProviderFragment*>(NodeFor(link, n.type, n.a, n.b));
}

static HRESULT NavTree(UiaLink* link, const std::vector<UiaNode>& t, int k, NavigateDirection dir, IRawElementProviderFragment** r) {
    *r = nullptr;
    int target = -1;
    const UiaNode& n = t[k];
    switch (dir) {
    case NavigateDirection_Parent: target = n.parent; break;
    case NavigateDirection_FirstChild: if (!n.kids.empty()) target = n.kids.front(); break;
    case NavigateDirection_LastChild: if (!n.kids.empty()) target = n.kids.back(); break;
    case NavigateDirection_NextSibling: case NavigateDirection_PreviousSibling: {
        if (n.parent < 0) break;
        const auto& kids = t[n.parent].kids;
        for (size_t s = 0; s < kids.size(); ++s) {
            if (kids[s] != k) continue;
            const ptrdiff_t m = (ptrdiff_t)s + (dir == NavigateDirection_NextSibling ? 1 : -1);
            if (m >= 0 && m < (ptrdiff_t)kids.size()) target = kids[m];
            break;
        }
        break;
    }
    }
    if (target >= 0) *r = ProviderFor(link, t, target);
    return S_OK;
}

namespace {

// Names a screen reader's scripts and tests can rely on: from what a control is or does, never from its label.
std::wstring AutomationId(const Window& w, int i) {
    const Ctl& c = w.ctls[i];
    if (!c.monitorId.empty()) return L"Show:" + c.monitorId;
    switch (c.kind) {
    case Kind::Reset: return L"Reset:" + w.ctls[c.owner].key;
    case Kind::Chevron: return c.subPage >= 0 ? L"OpenPage:" + std::to_wstring(c.subPage) : L"Expand:" + std::to_wstring(c.exp);
    case Kind::NavItem: return L"Page:" + std::to_wstring(c.owner);
    default: break;
    }
    if (!c.key.empty()) return c.key + (c.kind == Kind::Edit && c.key == L"Color" ? L"Hex" : L"");
    switch (c.action) {
    case kScope: return L"Scope";
    case kUrl: return L"Link:" + c.url + (c.args.empty() ? L"" : L" " + c.args);
    case kFileNote: return L"FileNote";
    case kProfile: return L"Profile";
    case kProfileName: return L"ProfileName";
    case kNewProfile: return L"NewProfile";
    case kDeleteProfile: return L"DeleteProfile";
    case kNone: return c.kind == Kind::Static ? L"DebugModeNote" : L"Control" + std::to_wstring(c.id);
    default: return L"Action" + std::to_wstring((int)c.action);
    }
}

// A link that does something here (copies, goes back) is a button; one that opens something else is a link.
bool ActsHere(Action a) {
    return a == kCopyReport || a == kCopyDigest || a == kOpenFolder || a == kOpenLog || a == kBack || a == kUseSaver;
}

}   // namespace

IFACEMETHODIMP Element::GetPropertyValue(PROPERTYID p, VARIANT* v) {
    v->vt = VT_EMPTY;
    const int i = Index();
    if (i < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    Window& w = *link_->w;
    const Ctl& c = w.ctls[i];
    auto str = [&](const std::wstring& s) { v->vt = VT_BSTR; v->bstrVal = Bstr(s); };
    auto boolean = [&](bool b) { v->vt = VT_BOOL; v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE; };
    switch (p) {
    case UIA_NamePropertyId: str(w.UiaName(i)); break;
    case UIA_HelpTextPropertyId: {
        const std::wstring d = w.UiaHelp(i);
        if (!d.empty()) str(d);
        break;
    }
    case UIA_ItemStatusPropertyId: {   // "Set for Monitor 2 only": the per-monitor override the dot shows
        const std::wstring s = w.UiaItemStatus(i);
        if (!s.empty()) str(s);
        break;
    }
    case UIA_FullDescriptionPropertyId:   // the SHA-256 of the offered zip: there to be read on request, not spoken
        if (c.action == kCopyDigest && !c.desc.empty()) str(c.desc);
        break;
    case UIA_AcceleratorKeyPropertyId:
        if (c.kind == Kind::NavItem) str(L"Ctrl+Tab");
        else if (c.action == kBack) str(L"Alt+Left");
        else if (c.kind == Kind::Static && c.action == kNone) str(L"Ctrl+Shift+D");
        break;
    case UIA_AutomationIdPropertyId: str(AutomationId(w, i)); break;
    case UIA_ControlTypePropertyId: {
        int t = UIA_ButtonControlTypeId;
        switch (c.kind) {
        case Kind::NavItem: t = UIA_TabItemControlTypeId; break;
        case Kind::Combo: case Kind::EditCombo: t = UIA_ComboBoxControlTypeId; break;
        case Kind::Slider: t = UIA_SliderControlTypeId; break;
        case Kind::Edit: t = UIA_EditControlTypeId; break;
        case Kind::Link: t = ActsHere(c.action) ? UIA_ButtonControlTypeId : UIA_HyperlinkControlTypeId; break;
        case Kind::Static: t = UIA_TextControlTypeId; break;
        default: break;
        }
        v->vt = VT_I4; v->lVal = t;
        break;
    }
    case UIA_LocalizedControlTypePropertyId:
        if (c.kind == Kind::Toggle) str(L"toggle switch");
        else if (c.kind == Kind::NavItem) str(L"page");
        break;
    case UIA_PositionInSetPropertyId: case UIA_SizeOfSetPropertyId:
        if (c.kind == Kind::NavItem) {
            const auto t = TreeOf(link_);
            const int k = FindNode(*t, UiaNode::Ctl, c.id, 0);
            if (k >= 0) { v->vt = VT_I4; v->lVal = p == UIA_PositionInSetPropertyId ? (*t)[k].pos : (*t)[k].size; }
        }
        break;
    case UIA_IsEnabledPropertyId: boolean(c.enabled); break;
    case UIA_IsKeyboardFocusablePropertyId: boolean(c.enabled && c.kind != Kind::Static); break;
    case UIA_HasKeyboardFocusPropertyId: boolean(w.FocusIndex() == i && ::GetFocus() == w.hwnd && w.PopupCtl() < 0); break;
    case UIA_IsOffscreenPropertyId: boolean(w.Offscreen(i)); break;
    case UIA_IsControlElementPropertyId: case UIA_IsContentElementPropertyId: boolean(true); break;
    case UIA_ClassNamePropertyId: str(L"OverlookSettingsControl"); break;
    case UIA_FrameworkIdPropertyId: str(L"Overlook"); break;
    default: break;
    }
    return S_OK;
}

IFACEMETHODIMP Node::GetPropertyValue(PROPERTYID p, VARIANT* v) {
    v->vt = VT_EMPTY;
    std::shared_ptr<const std::vector<UiaNode>> t; int k;
    if (!Find(t, k)) return UIA_E_ELEMENTNOTAVAILABLE;
    const UiaNode& n = (*t)[k];
    auto str = [&](const std::wstring& s) { v->vt = VT_BSTR; v->bstrVal = Bstr(s); };
    auto boolean = [&](bool b) { v->vt = VT_BOOL; v->boolVal = b ? VARIANT_TRUE : VARIANT_FALSE; };
    switch (p) {
    case UIA_NamePropertyId: str(n.name); break;
    case UIA_HelpTextPropertyId: if (!n.help.empty()) str(n.help); break;
    case UIA_AutomationIdPropertyId: {
        static const wchar_t* const kNames[] = { L"Root", L"Ctl", L"Pages", L"Page", L"Breadcrumb", L"Title", L"Heading", L"Note",
                                                 L"Preview", L"Expander", L"Options", L"Option" };
        static_assert(ARRAYSIZE(kNames) == UiaNode::PopupItem + 1, "a name for each UiaNode::Type");
        str(std::wstring(kNames[n.type]) + (n.type == UiaNode::Pane || n.type == UiaNode::Tab ? L"" : L":" + std::to_wstring(n.a) +
            (n.type == UiaNode::PopupItem ? L"." + std::to_wstring(n.b) : L"")));
        break;
    }
    case UIA_ControlTypePropertyId: {
        int ct = UIA_GroupControlTypeId;
        switch (n.type) {
        case UiaNode::Tab: ct = UIA_TabControlTypeId; break;
        case UiaNode::Pane: ct = UIA_PaneControlTypeId; break;
        case UiaNode::Title: case UiaNode::Header: case UiaNode::Text: ct = UIA_TextControlTypeId; break;
        case UiaNode::Preview: ct = UIA_ImageControlTypeId; break;
        case UiaNode::PopupList: ct = UIA_ListControlTypeId; break;
        case UiaNode::PopupItem: ct = UIA_ListItemControlTypeId; break;
        default: break;
        }
        v->vt = VT_I4; v->lVal = ct;
        break;
    }
    case UIA_HeadingLevelPropertyId:
        if (n.heading) { v->vt = VT_I4; v->lVal = n.heading == 1 ? HeadingLevel1 : HeadingLevel2; }
        break;
    case UIA_LiveSettingPropertyId:
        if (n.live) { v->vt = VT_I4; v->lVal = Polite; }
        break;
    case UIA_PositionInSetPropertyId: case UIA_SizeOfSetPropertyId:
        if (n.size) { v->vt = VT_I4; v->lVal = p == UIA_PositionInSetPropertyId ? n.pos : n.size; }
        break;
    case UIA_IsEnabledPropertyId: boolean(true); break;
    case UIA_IsKeyboardFocusablePropertyId: boolean(n.type == UiaNode::PopupItem); break;
    case UIA_HasKeyboardFocusPropertyId: boolean(n.focused); break;
    case UIA_IsOffscreenPropertyId: boolean(n.offscreen); break;
    case UIA_IsControlElementPropertyId: boolean(true); break;
    case UIA_IsContentElementPropertyId: boolean(n.type != UiaNode::Pane && n.type != UiaNode::Tab); break;
    case UIA_ClassNamePropertyId: str(L"OverlookSettingsGroup"); break;
    case UIA_FrameworkIdPropertyId: str(L"Overlook"); break;
    default: break;
    }
    return S_OK;
}

IFACEMETHODIMP Element::Navigate(NavigateDirection dir, IRawElementProviderFragment** r) {
    *r = nullptr;
    if (Index() < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    const auto t = TreeOf(link_);
    const int k = FindNode(*t, UiaNode::Ctl, id_, 0);
    if (k < 0) {   // not in the page that is shown: its parent is the window
        if (dir == NavigateDirection_Parent && link_->root) { *r = link_->root; link_->root->AddRef(); }
        return S_OK;
    }
    return NavTree(link_, *t, k, dir, r);
}

IFACEMETHODIMP Element::get_FragmentRoot(IRawElementProviderFragmentRoot** r) {
    *r = nullptr;
    if (Index() < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    if (link_->root) { *r = link_->root; link_->root->AddRef(); }
    return S_OK;
}

IFACEMETHODIMP Element::get_SelectionContainer(IRawElementProviderSimple** r) {
    *r = nullptr;
    if (Index() < 0) return UIA_E_ELEMENTNOTAVAILABLE;
    if (Node* tab = NodeFor(link_, UiaNode::Tab, 0, 0)) *r = static_cast<IRawElementProviderSimple*>(tab);
    return S_OK;
}

IFACEMETHODIMP Node::get_FragmentRoot(IRawElementProviderFragmentRoot** r) {
    *r = nullptr;
    if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
    if (link_->root) { *r = link_->root; link_->root->AddRef(); }
    return S_OK;
}

IFACEMETHODIMP Root::Navigate(NavigateDirection dir, IRawElementProviderFragment** r) {
    *r = nullptr;
    if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
    if (dir == NavigateDirection_FirstChild || dir == NavigateDirection_LastChild) {
        const auto t = TreeOf(link_);
        return NavTree(link_, *t, 0, dir, r);
    }
    return S_OK;
}

IFACEMETHODIMP Root::ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** r) {
    *r = nullptr;
    if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
    Window& w = *link_->w;
    const POINT pt{ (LONG)x, (LONG)y };
    const int opt = w.PopupItemAt(pt);   // over an open drop-down's list
    if (opt >= 0 && w.PopupCtl() >= 0) {
        if (Node* n = NodeFor(link_, UiaNode::PopupItem, w.ctls[w.PopupCtl()].id, opt)) { *r = static_cast<IRawElementProviderFragment*>(n); return S_OK; }
    }
    const int i = w.CtlAtScreen(pt);
    if (i >= 0) *r = static_cast<IRawElementProviderFragment*>(ElementFor(link_, i));
    else { *r = this; AddRef(); }
    return S_OK;
}

IFACEMETHODIMP Root::GetFocus(IRawElementProviderFragment** r) {
    *r = nullptr;
    if (!link_->w) return UIA_E_ELEMENTNOTAVAILABLE;
    Window& w = *link_->w;
    if (w.PopupCtl() >= 0 && w.PopupHot() >= 0) {   // an open list: its hot item has the focus
        if (Node* n = NodeFor(link_, UiaNode::PopupItem, w.ctls[w.PopupCtl()].id, w.PopupHot())) *r = static_cast<IRawElementProviderFragment*>(n);
        return S_OK;
    }
    const int i = w.FocusIndex();
    if (i >= 0 && ::GetFocus() == w.hwnd) *r = static_cast<IRawElementProviderFragment*>(ElementFor(link_, i));
    return S_OK;
}

// ------------------------------------------------------------------ the window's side

static UiaLink* Link(Window& w) {
    if (!w.uia) {
        w.uia = new UiaLink();
        w.uia->w = &w;
        w.uia->root = new Root(w.uia);
    }
    return w.uia;
}

LRESULT UiaGetObject(Window& w, WPARAM wp, LPARAM lp) {
    if ((LONG)lp == UiaRootObjectId && !w.uiaClosed) return UiaReturnRawElementProvider(w.hwnd, wp, lp, Link(w)->root);
    return DefWindowProcW(w.hwnd, WM_GETOBJECT, wp, lp);
}

bool UiaListening(Window& w) { return w.uia && UiaClientsAreListening(); }

void UiaRaiseFocus(Window& w, int i) {
    if (!w.uia || !UiaClientsAreListening() || i < 0) return;
    if (Element* e = ElementFor(w.uia, i)) { UiaRaiseAutomationEvent(e, UIA_AutomationFocusChangedEventId); e->Release(); }
}

void UiaRaiseToggle(Window& w, int i, bool on) {
    if (!w.uia || !UiaClientsAreListening() || i < 0) return;
    if (Element* e = ElementFor(w.uia, i)) {
        VARIANT o{}, n{};
        o.vt = n.vt = VT_I4;
        o.lVal = on ? ToggleState_Off : ToggleState_On;
        n.lVal = on ? ToggleState_On : ToggleState_Off;
        UiaRaiseAutomationPropertyChangedEvent(e, UIA_ToggleToggleStatePropertyId, o, n);
        e->Release();
    }
}

void UiaRaiseValue(Window& w, int i) {
    if (!w.uia || !UiaClientsAreListening() || i < 0 || i >= (int)w.ctls.size()) return;
    Element* e = ElementFor(w.uia, i);
    if (!e) return;
    const Ctl& c = w.ctls[i];
    VARIANT o{}, n{};
    if (c.kind == Kind::Slider) {
        n.vt = VT_R8; n.dblVal = w.SliderValue(i);
        UiaRaiseAutomationPropertyChangedEvent(e, UIA_RangeValueValuePropertyId, o, n);
        n.vt = VT_BSTR; n.bstrVal = Bstr(w.ValueText(i));   // ... and as text ("80 %", "Off")
        UiaRaiseAutomationPropertyChangedEvent(e, UIA_ValueValuePropertyId, o, n);
        VariantClear(&n);
    } else if (c.kind == Kind::Combo || c.kind == Kind::EditCombo || c.kind == Kind::Edit) {
        n.vt = VT_BSTR; n.bstrVal = Bstr(w.ValueText(i));
        UiaRaiseAutomationPropertyChangedEvent(e, UIA_ValueValuePropertyId, o, n);
        VariantClear(&n);
        if (c.kind != Kind::Edit) {
            VARIANT s{};
            s.vt = VT_I4;
            s.lVal = w.PopupOpenFor(i) ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
            UiaRaiseAutomationPropertyChangedEvent(e, UIA_ExpandCollapseExpandCollapseStatePropertyId, o, s);
        }
    }
    e->Release();
}

// A control's name changed (the report link's "Copy" -> "Copied").
void UiaRaiseName(Window& w, int i, const std::wstring& was) {
    if (!w.uia || !UiaClientsAreListening() || i < 0 || i >= (int)w.ctls.size()) return;
    Element* e = ElementFor(w.uia, i);
    if (!e) return;
    VARIANT o{}, n{};
    o.vt = VT_BSTR; o.bstrVal = Bstr(was);
    n.vt = VT_BSTR; n.bstrVal = Bstr(w.UiaName(i));
    UiaRaiseAutomationPropertyChangedEvent(e, UIA_NamePropertyId, o, n);
    VariantClear(&o);
    VariantClear(&n);
    e->Release();
}

void UiaRaiseNotice(Window& w, int i, const std::wstring& text, const wchar_t* activity) {
    if (!w.uia || !UiaClientsAreListening() || i < 0 || i >= (int)w.ctls.size() || text.empty()) return;
    Element* e = ElementFor(w.uia, i);
    if (!e) return;
    BSTR s = Bstr(text), id = Bstr(activity);
    UiaRaiseNotificationEvent(e, NotificationKind_ActionCompleted, NotificationProcessing_ImportantMostRecent, s, id);
    SysFreeString(s);
    SysFreeString(id);
    e->Release();
}

void UiaRaiseStructure(Window& w, UiaNode::Type type, int a) {
    if (!UiaListening(w)) return;
    IRawElementProviderSimple* p = nullptr;
    switch (type) {
    case UiaNode::Root: p = w.uia->root; if (p) p->AddRef(); break;
    case UiaNode::Ctl: p = ElementFor(w.uia, a); break;
    default: p = NodeFor(w.uia, type, a, 0); break;
    }
    if (!p) return;
    UiaRaiseStructureChangedEvent(p, StructureChangeType_ChildrenInvalidated, nullptr, 0);
    p->Release();
}

void UiaRaiseSelected(Window& w, int i) {
    if (!UiaListening(w) || i < 0) return;
    Element* e = ElementFor(w.uia, i);
    if (!e) return;
    VARIANT o{}, n{};
    o.vt = n.vt = VT_BOOL;
    o.boolVal = VARIANT_FALSE; n.boolVal = VARIANT_TRUE;
    UiaRaiseAutomationPropertyChangedEvent(e, UIA_SelectionItemIsSelectedPropertyId, o, n);
    UiaRaiseAutomationEvent(e, UIA_SelectionItem_ElementSelectedEventId);
    e->Release();
}

void UiaRaiseStatus(Window& w, int i) {
    if (!UiaListening(w) || i < 0 || i >= (int)w.ctls.size()) return;
    Element* e = ElementFor(w.uia, i);
    if (!e) return;
    VARIANT o{}, n{};
    n.vt = VT_BSTR; n.bstrVal = Bstr(w.UiaItemStatus(i));
    UiaRaiseAutomationPropertyChangedEvent(e, UIA_ItemStatusPropertyId, o, n);
    VariantClear(&n);
    n.vt = VT_BSTR; n.bstrVal = Bstr(w.UiaHelp(i));
    UiaRaiseAutomationPropertyChangedEvent(e, UIA_HelpTextPropertyId, o, n);
    VariantClear(&n);
    e->Release();
}

void UiaRaiseEnabled(Window& w, int i, bool now) {
    if (!UiaListening(w) || i < 0 || i >= (int)w.ctls.size() || !w.Shown(w.ctls[i])) return;
    Element* e = ElementFor(w.uia, i);
    if (!e) return;
    VARIANT o{}, n{};
    o.vt = n.vt = VT_BOOL;
    o.boolVal = now ? VARIANT_FALSE : VARIANT_TRUE;
    n.boolVal = now ? VARIANT_TRUE : VARIANT_FALSE;
    UiaRaiseAutomationPropertyChangedEvent(e, UIA_IsEnabledPropertyId, o, n);
    e->Release();
}

void UiaRaisePopupFocus(Window& w) {
    if (!UiaListening(w) || w.PopupCtl() < 0 || w.PopupHot() < 0) return;
    if (Node* n = NodeFor(w.uia, UiaNode::PopupItem, w.ctls[w.PopupCtl()].id, w.PopupHot())) {
        UiaRaiseAutomationEvent(n, UIA_AutomationFocusChangedEventId);
        n->Release();
    }
}

void UiaRaiseItemSelected(Window& w, int i, int opt) {
    if (!UiaListening(w) || i < 0 || i >= (int)w.ctls.size()) return;
    if (Node* n = NodeFor(w.uia, UiaNode::PopupItem, w.ctls[i].id, opt)) {
        UiaRaiseAutomationEvent(n, UIA_SelectionItem_ElementSelectedEventId);
        n->Release();
    }
}

void UiaRaiseExpanded(Window& w, int expId, bool open) {
    if (!UiaListening(w)) return;
    if (Node* n = NodeFor(w.uia, UiaNode::Expander, expId, 0)) {
        VARIANT o{}, s{};
        o.vt = s.vt = VT_I4;
        o.lVal = open ? ExpandCollapseState_Collapsed : ExpandCollapseState_Expanded;
        s.lVal = open ? ExpandCollapseState_Expanded : ExpandCollapseState_Collapsed;
        UiaRaiseAutomationPropertyChangedEvent(n, UIA_ExpandCollapseExpandCollapseStatePropertyId, o, s);
        UiaRaiseStructureChangedEvent(n, StructureChangeType_ChildrenInvalidated, nullptr, 0);
        n->Release();
    }
    for (size_t i = 0; i < w.ctls.size(); ++i)   // the chevron says "Expand X" or "Collapse X"
        if (w.ctls[i].kind == Kind::Chevron && w.ctls[i].exp == expId)
            UiaRaiseName(w, (int)i, (open ? L"Expand " : L"Collapse ") + w.ctls[i].label);
}

void UiaRaiseLive(Window& w, int item) {
    if (!UiaListening(w)) return;
    if (Node* n = NodeFor(w.uia, UiaNode::Text, item, 0)) {
        UiaRaiseAutomationEvent(n, UIA_LiveRegionChangedEventId);
        n->Release();
    }
}

void UiaDetach(Window& w) {
    w.uiaClosed = true;   // no new link from here on: nothing would detach it
    if (!w.uia) return;
    UiaLink* link = w.uia;
    if (w.hwnd) {
        UiaReturnRawElementProvider(w.hwnd, 0, 0, nullptr);   // UIA lets go of this window's providers
        // UiaDisconnectProvider calls back into the providers (Navigate), which look others up in these lists and
        // may add to them: so by index, and nothing is released before the last one is disconnected.
        for (size_t c = 0, n = 0; c < link->cache.size() || n < link->nodes.size();)
            UiaDisconnectProvider(c < link->cache.size() ? static_cast<IRawElementProviderSimple*>(link->cache[c++].second)
                                                         : static_cast<IRawElementProviderSimple*>(link->nodes[n++].node));
        if (link->root) UiaDisconnectProvider(link->root);
    }
    w.uia = nullptr;
    link->w = nullptr;   // providers a client still holds answer "not available"
    link->frozen.reset();
    for (auto& e : link->cache) e.second->Release();
    link->cache.clear();
    for (auto& e : link->nodes) e.node->Release();
    link->nodes.clear();
    if (link->root) { link->root->Release(); link->root = nullptr; }
    link->Release();
}

// ------------------------------------------------------------------ --settings-shot: walk the providers

namespace {

const wchar_t* TypeName(int t) {
    switch (t) {
    case UIA_ButtonControlTypeId: return L"Button";
    case UIA_ComboBoxControlTypeId: return L"ComboBox";
    case UIA_EditControlTypeId: return L"Edit";
    case UIA_GroupControlTypeId: return L"Group";
    case UIA_HyperlinkControlTypeId: return L"Hyperlink";
    case UIA_ImageControlTypeId: return L"Image";
    case UIA_ListControlTypeId: return L"List";
    case UIA_ListItemControlTypeId: return L"ListItem";
    case UIA_PaneControlTypeId: return L"Pane";
    case UIA_SliderControlTypeId: return L"Slider";
    case UIA_TabControlTypeId: return L"Tab";
    case UIA_TabItemControlTypeId: return L"TabItem";
    case UIA_TextControlTypeId: return L"Text";
    default: return L"?";
    }
}

std::wstring RuntimeIdText(IRawElementProviderFragment* f) {
    SAFEARRAY* sa = nullptr;
    std::wstring s;
    if (SUCCEEDED(f->GetRuntimeId(&sa)) && sa) {
        LONG lo = 0, hi = -1;
        SafeArrayGetLBound(sa, 1, &lo);
        SafeArrayGetUBound(sa, 1, &hi);
        for (LONG k = lo; k <= hi; ++k) { int x = 0; SafeArrayGetElement(sa, &k, &x); s += (s.empty() ? L"" : L".") + std::to_wstring(x); }
        SafeArrayDestroy(sa);
    }
    return s;
}

std::wstring PropText(IRawElementProviderSimple* e, PROPERTYID p) {
    VARIANT v;
    VariantInit(&v);
    std::wstring s;
    if (SUCCEEDED(e->GetPropertyValue(p, &v))) {
        if (v.vt == VT_BSTR && v.bstrVal) s = v.bstrVal;
        else if (v.vt == VT_I4) s = std::to_wstring(v.lVal);
        else if (v.vt == VT_BOOL) s = v.boolVal ? L"true" : L"false";
    }
    VariantClear(&v);
    return s;
}

struct Walker {
    Window& w;
    std::wstring& out;
    int failures = 0;
    std::set<std::wstring> ids;
    int count = 0;
    void Fail(const std::wstring& s) { out += L"FAIL: " + s + L"\r\n"; ++failures; }

    // Walks the children of f; every child must agree with its parent and its siblings, and have a unique id.
    void Walk(IRawElementProviderFragment* f, IRawElementProviderSimple* simple, int depth, const std::wstring& path) {
        std::vector<IRawElementProviderFragment*> kids;
        IRawElementProviderFragment* c = nullptr;
        f->Navigate(NavigateDirection_FirstChild, &c);
        while (c) {
            kids.push_back(c);
            IRawElementProviderFragment* nx = nullptr;
            c->Navigate(NavigateDirection_NextSibling, &nx);
            c = nx;
            if (kids.size() > 2000) { Fail(path + L": sibling chain does not end"); break; }
        }
        // the same list from the end
        IRawElementProviderFragment* last = nullptr;
        f->Navigate(NavigateDirection_LastChild, &last);
        if ((last == nullptr) != kids.empty()) Fail(path + L": FirstChild and LastChild disagree");
        else if (last) {
            IUnknown *a = nullptr, *b = nullptr;
            last->QueryInterface(__uuidof(IUnknown), (void**)&a);
            kids.back()->QueryInterface(__uuidof(IUnknown), (void**)&b);
            if (a != b) Fail(path + L": LastChild is not the end of the NextSibling chain");
            if (a) a->Release();
            if (b) b->Release();
        }
        if (last) last->Release();
        IUnknown* fu = nullptr;
        f->QueryInterface(__uuidof(IUnknown), (void**)&fu);
        for (size_t k = 0; k < kids.size(); ++k) {
            IRawElementProviderFragment* kid = kids[k];
            IRawElementProviderSimple* ks = nullptr;
            kid->QueryInterface(__uuidof(IRawElementProviderSimple), (void**)&ks);
            ++count;
            const std::wstring id = RuntimeIdText(kid);
            const std::wstring type = TypeName(_wtoi(PropText(ks, UIA_ControlTypePropertyId).c_str()));
            const std::wstring name = PropText(ks, UIA_NamePropertyId);
            const std::wstring here = path + L"/" + type + L"[" + name + L"]";
            if (id.empty() || !ids.insert(id).second) Fail(here + L": runtime id missing or repeated (" + id + L")");
            // Parent
            IRawElementProviderFragment* par = nullptr;
            kid->Navigate(NavigateDirection_Parent, &par);
            IUnknown* pu = nullptr;
            if (par) par->QueryInterface(__uuidof(IUnknown), (void**)&pu);
            if (pu != fu) Fail(here + L": Parent is not the node it was found under");
            if (pu) pu->Release();
            if (par) par->Release();
            // PreviousSibling
            IRawElementProviderFragment* prev = nullptr;
            kid->Navigate(NavigateDirection_PreviousSibling, &prev);
            if ((prev == nullptr) != (k == 0)) Fail(here + L": PreviousSibling wrong");
            if (prev) prev->Release();
            // the line in the dump
            std::wstring line(depth * 2, L' ');
            line += type + L" \"" + name + L"\"";
            const std::wstring aid = PropText(ks, UIA_AutomationIdPropertyId), help = PropText(ks, UIA_HelpTextPropertyId),
                               status = PropText(ks, UIA_ItemStatusPropertyId), head = PropText(ks, UIA_HeadingLevelPropertyId),
                               live = PropText(ks, UIA_LiveSettingPropertyId), pos = PropText(ks, UIA_PositionInSetPropertyId),
                               size = PropText(ks, UIA_SizeOfSetPropertyId), en = PropText(ks, UIA_IsEnabledPropertyId),
                               focusable = PropText(ks, UIA_IsKeyboardFocusablePropertyId);
            line += L"  id=" + aid;
            if (!help.empty()) line += L"  help=\"" + help + L"\"";
            if (!status.empty()) line += L"  status=\"" + status + L"\"";
            if (!head.empty()) line += L"  heading=" + head;
            if (!live.empty()) line += L"  live=" + live;
            if (!pos.empty()) line += L"  " + pos + L"/" + size;
            if (en == L"false") line += L"  disabled";
            // patterns
            std::wstring pat;
            struct { PATTERNID id; const wchar_t* n; } kPat[] = { { UIA_InvokePatternId, L"Invoke" }, { UIA_TogglePatternId, L"Toggle" },
                { UIA_RangeValuePatternId, L"RangeValue" }, { UIA_ValuePatternId, L"Value" }, { UIA_ExpandCollapsePatternId, L"ExpandCollapse" },
                { UIA_SelectionPatternId, L"Selection" }, { UIA_SelectionItemPatternId, L"SelectionItem" }, { UIA_ScrollItemPatternId, L"ScrollItem" } };
            std::set<int> has;
            for (auto& p : kPat) {
                IUnknown* pp = nullptr;
                if (SUCCEEDED(ks->GetPatternProvider(p.id, &pp)) && pp) { pat += (pat.empty() ? L"" : L",") + std::wstring(p.n); has.insert(p.id); pp->Release(); }
            }
            line += L"  [" + pat + L"]";
            if (type == L"Expander" || (type == L"Group" && has.count(UIA_ExpandCollapsePatternId))) {
                ExpandCollapseState st{};
                IExpandCollapseProvider* ec = nullptr;
                if (SUCCEEDED(kid->QueryInterface(__uuidof(IExpandCollapseProvider), (void**)&ec)) && ec) { ec->get_ExpandCollapseState(&st); ec->Release(); }
                line += st == ExpandCollapseState_Expanded ? L"  expanded" : L"  collapsed";
            }
            out += line + L"\r\n";
            // checks
            if (focusable == L"true" && name.empty()) Fail(here + L": a focusable element has no name");
            if (type == L"ComboBox" && !(has.count(UIA_ExpandCollapsePatternId) && has.count(UIA_ValuePatternId))) Fail(here + L": combo without ExpandCollapse and Value");
            if (type == L"Slider" && !(has.count(UIA_RangeValuePatternId) && has.count(UIA_ValuePatternId))) Fail(here + L": slider without RangeValue and Value text");
            if (type == L"TabItem" && (!has.count(UIA_SelectionItemPatternId) || pos.empty())) Fail(here + L": tab item without SelectionItem or a place in the set");
            if (type == L"ListItem" && (!has.count(UIA_SelectionItemPatternId) || pos.empty())) Fail(here + L": list item without SelectionItem or a place in the set");
            if (type == L"Text" && name.empty()) Fail(here + L": empty text");
            if (type == L"Hyperlink" && name.empty()) Fail(here + L": link without a name");
            Walk(kid, ks, depth + 1, here);
            if (ks) ks->Release();
        }
        if (fu) fu->Release();
        for (auto* k : kids) k->Release();
        (void)simple;
    }
};

}   // namespace

// Walks the whole provider tree of the window as it stands (no window, no screen reader): the parent, child and
// sibling links must agree, runtime ids must be unique, controls need names and their patterns. `report` gets
// the tree as text. Returns the number of problems.
int UiaSelfCheck(Window& w, std::wstring& report) {
    UiaLink* link = Link(w);
    link->frozen = std::make_shared<const std::vector<UiaNode>>(w.UiaTree());   // (one tree for the whole walk)
    Walker wk{ w, report };
    IRawElementProviderFragment* root = link->root;
    wk.Walk(root, link->root, 0, L"");
    for (size_t i = 0; i < w.ctls.size(); ++i)
        if (const Ctl& c = w.ctls[i]; !c.enabled && !c.dependsOn.empty() && w.UiaHelp((int)i).find(L"Needs ") == std::wstring::npos)
            wk.Fail(c.label + L": greyed, and the help doesn't say why");
    // the page list: exactly one selected item, and the Selection pattern names it
    for (size_t k = 1; k < link->frozen->size(); ++k) {
        const UiaNode& n = (*link->frozen)[k];
        if (n.type != UiaNode::Tab && n.type != UiaNode::PopupList) continue;
        int sel = 0;
        for (int c : n.kids) sel += (*link->frozen)[c].selected;
        if (sel > 1 || (n.type == UiaNode::Tab && sel != 1)) wk.Fail(L"selection container with " + std::to_wstring(sel) + L" selected items");
        Node* node = NodeFor(link, n.type, n.a, n.b);
        SAFEARRAY* sa = nullptr;
        if (node && SUCCEEDED(node->GetSelection(&sa)) && sa) {
            LONG lo = 0, hi = -1;
            SafeArrayGetLBound(sa, 1, &lo);
            SafeArrayGetUBound(sa, 1, &hi);
            if (hi - lo + 1 != sel) wk.Fail(L"GetSelection disagrees with the selected items");
            SafeArrayDestroy(sa);
        }
        if (node) node->Release();
    }
    link->frozen.reset();
    report += L"\r\n" + std::to_wstring(wk.count) + L" elements, " + std::to_wstring(wk.failures) + L" problems\r\n";
    return wk.failures;
}

}   // namespace sw
