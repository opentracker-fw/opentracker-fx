// RING effect module: Ring Mod and Wavefold as per-instance effects
// (modules/module.h).
#include "modules/module.h"
#include "ringfold.h"

namespace ot {
namespace mod {

namespace {

const ModuleInfo kInfo = {"RING", kModuleApi, 100, "Ring Mod", kCapEffect, 0, 0, 0, 14500, 3};

class Module final : public IModule {
public:
    const ModuleInfo& info() const override { return kInfo; }
    bool attach(ModuleHost&) override { return true; }
    audio::IEffect* effect(int i) override {
        return i == 0 ? static_cast<audio::IEffect*>(&audio::ringfold::gRingEffect)
                      : (i == 1 ? static_cast<audio::IEffect*>(&audio::ringfold::gFoldEffect) : nullptr);
    }
};

Module gModule;

}  // namespace

IModule& ringfoldModule() { return gModule; }

}  // namespace mod
}  // namespace ot
