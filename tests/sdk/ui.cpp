#include <engine/ui/ui_origin.hpp>

int main() {
    using namespace omg::ui;
    if (classifyOrigin("omg://panel/index.html") != OriginPolicy::GameVirtual) return 1;
    if (classifyOrigin("https://panel.omg:443/index.html") != OriginPolicy::PublicWeb) return 2;
    if (classifyOrigin("omg://panel/../settings") != OriginPolicy::Denied) return 3;
    if (classifyOrigin("https://panel.omg:65536/") != OriginPolicy::Denied) return 4;
}
