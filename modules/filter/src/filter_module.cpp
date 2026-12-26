// FILT effect module: the Filter as a per-instance effect (modules/module.h).
#include "filter.h"
#include "modules/module.h"

namespace ot {
namespace mod {

namespace {

const ModuleInfo kInfo = {"FILT", kModuleApi, 100, "Filter", kCapEffect, 0, 0, 0, 8500, 3};

class Module final : public IModule {
public:
    const ModuleInfo& info() const override { return kInfo; }
    bool attach(ModuleHost&) override { return true; }
    audio::IEffect* effect(int i) override { return i == 0 ? &audio::filt::gFilterEffect : nullptr; }
};

Module gModule;

}  // namespace

IModule& filterModule() { return gModule; }

}  // namespace mod
}  // namespace ot
