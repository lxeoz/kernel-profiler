#include "gui/view.h"

#include <algorithm>
#include <string_view>
#include <tuple>

namespace kprof::gui
{
namespace
{
std::vector<RegisteredView>& registry()
{
    // Static inside the function, because the registrations run before main in an undefined order.
    static std::vector<RegisteredView> views;
    return views;
}
}

RegisterView::RegisterView(ViewInfo info, ViewFactory make)
{
    auto& views = registry();
    RegisteredView view{ info, make };
    auto before = [](const RegisteredView& a, const RegisteredView& b) {
        return std::tuple(a.info.area, a.info.order, std::string_view(a.info.id)) < std::tuple(b.info.area, b.info.order, std::string_view(b.info.id));
    };
    views.insert(std::ranges::upper_bound(views, view, before), view);
}

const std::vector<RegisteredView>& registeredViews() { return registry(); }

std::vector<const RegisteredView*> viewsByKey()
{
    constexpr size_t kKeys = 9;
    std::vector<const RegisteredView*> out;
    for (bool advanced : { false, true })
        for (const RegisteredView& type : registeredViews())
            if (!type.info.advanced != advanced && out.size() < kKeys) out.push_back(&type);
    return out;
}
}
