// ODST effect module: Overdrive and Distortion as per-instance effects
// (modules/module.h).
#include "modules/module.h"
#include "overdrive.h"

namespace ot {
namespace mod {

namespace {

const ModuleInfo kInfo = {"ODST", kModuleApi, 100, "Overdrive", kCapEffect, 0, 0, 0, 14500, 3};

class Module final : public IModule {
public:
    const ModuleInfo& info() const override { return kInfo; }
    bool attach(ModuleHost&) override { return true; }
    audio::IEffect* effect(int i) override {
        return i == 0 ? static_cast<audio::IEffect*>(&audio::odst::gOverdriveEffect)
                      : (i == 1 ? static_cast<audio::IEffect*>(&audio::odst::gDistortionEffect) : nullptr);
    }
};

Module gModule;

}  // namespace

IModule& overdriveModule() { return gModule; }

}  // namespace mod
}  // namespace ot
