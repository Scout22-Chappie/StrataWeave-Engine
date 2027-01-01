#pragma once
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace omg {
struct OpticalSettings {
    unsigned shadowTaps{12}; // zero selects the reference kernel
    bool gtao{true}, contact{true}, multiBounce{true}, autoExposure{true}, instant{};
    bool grade{true};
    bool ssr{true}, volumetrics{true}, clearcoat{true}, taa{true}, specAA{true};
    float historyWeight{.88f};
    float bloom{.045f}, streak{.14f}, vignette{.065f};
    float threshold{2.0f}, knee{.55f};
    float minEV{-.75f}, maxEV{1.85f}, contractRate{5.5f}, expandRate{1.35f};
    bool operator==(const OpticalSettings &) const = default;

    static OpticalSettings off() {
        return {.shadowTaps=0, .gtao=false, .contact=false, .multiBounce=false,
                .autoExposure=false, .grade=false, .ssr=false, .volumetrics=false,
                .clearcoat=false, .taa=false, .specAA=false, .bloom=0, .streak=0, .vignette=0};
    }
    void validate() const {
        if ((shadowTaps && (shadowTaps < 12 || shadowTaps > 16)) ||
            !(historyWeight >= 0 && historyWeight < 1 && bloom >= 0 && bloom <= .25f && streak >= 0 && streak <= 1 &&
              vignette >= 0 && vignette <= 1 && knee > 0 && knee <= threshold && threshold <= 1000 &&
              minEV >= -8 && minEV <= maxEV && maxEV <= 8 &&
              contractRate > 0 && contractRate <= 100 && expandRate > 0 && expandRate <= 100))
            throw std::invalid_argument("invalid optical settings");
    }
};

constexpr bool useTransport(const OpticalSettings &s) {
    return s.ssr || s.volumetrics || (s.taa && !s.instant);
}

inline OpticalSettings opticalPreset(std::string_view options) {
    OpticalSettings s;
    if (options == "off") return OpticalSettings::off();
    while (!options.empty()) {
        auto end = options.find(',');
        auto key = options.substr(0, end);
        if (key == "no-pcf") s.shadowTaps = 0;
        else if (key == "pcf16") s.shadowTaps = 16;
        else if (key == "no-ao") s.gtao = false;
        else if (key == "no-contact") s.contact = false;
        else if (key == "no-bounce") s.multiBounce = false;
        else if (key == "no-grade") s.grade = false;
        else if (key == "no-bloom") s.bloom = 0;
        else if (key == "no-streak") s.streak = 0;
        else if (key == "no-vignette") s.vignette = 0;
        else if (key == "fixed") s.autoExposure = false;
        else if (key == "no-ssr") s.ssr = false;
        else if (key == "no-volumetrics") s.volumetrics = false;
        else if (key == "no-clearcoat") s.clearcoat = false;
        else if (key == "no-taa") s.taa = false;
        else if (key == "no-spec-aa") s.specAA = false;
        else if (key == "instant") s.instant = true;
        else throw std::invalid_argument("unknown OMG_OPTICS option");
        if (end == options.npos) break;
        options.remove_prefix(end+1);
        if (options.empty()) throw std::invalid_argument("empty OMG_OPTICS option");
    }
    return s;
}
} // namespace omg
