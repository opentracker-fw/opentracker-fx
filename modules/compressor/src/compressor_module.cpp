// COMP effect module: the Compressor as a per-instance effect (modules/module.h).
#include "compressor.h"
#include "modules/module.h"

namespace ot {
namespace mod {

namespace {

const ModuleInfo kInfo = {"COMP", kModuleApi, 100, "Compressor", kCapEffect, 0, 0, 0, 5000, 3};

class Module final : public IModule {
public:
    const ModuleInfo& info() const override { return kInfo; }
    bool attach(ModuleHost&) override { return true; }
    audio::IEffect* effect(int i) override { return i == 0 ? &audio::comp::gCompressorEffect : nullptr; }
};

Module gModule;

}  // namespace

IModule& compressorModule() { return gModule; }

}  // namespace mod
}  // namespace ot
