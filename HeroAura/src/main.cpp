#include "Config.h"
#include "Hooks.h"
#include "Rules.h"
#include "TrayIcons.h"

namespace {

std::filesystem::path GetGameRoot()
{
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        const auto len = ::GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (len < buf.size()) {
            buf.resize(len);
            break;
        }
        buf.resize(buf.size() * 2);
    }
    // <game>\_windows\win64\Darkest.exe -> 上溯三级到游戏根目录
    return std::filesystem::path{ buf }.parent_path().parent_path().parent_path();
}

// DllMain 持着 loader lock，扫目录 / 安装 hook 全部放到工作线程。
DWORD WINAPI Worker(LPVOID)
{
    const auto root = GetGameRoot();
    const auto cfgPath = root / "DDModLoader" / "cfg" / "hero_aura.cfg";

    HeroAura::Config::Data cfg;
    if (!HeroAura::Config::Load(cfgPath.string(), cfg)) {
        WARN("cannot load/generate cfg, using built-in defaults: {}", cfgPath.string());
    }
    if (cfg.debug) dku::Logger::EnableDebug();
    if (!cfg.enabled) {
        INFO("disabled by cfg; no hooks installed");
        return 0;
    }

    HeroAura::AuraMap rules;
    HeroAura::LoadRules(root.wstring(), rules);
    std::size_t withAura = 0;
    for (const auto& [id, aura] : rules) {
        if (!aura.empty()) ++withAura;
    }
    INFO("hero info scan: {} classes, {} with aura params", rules.size(), withAura);
    if (withAura == 0) {
        INFO("no .living_other_enemy_buffs / .living_hero_buff_instance_ids in hero info; game left untouched");
        return 0;
    }

    const auto base = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr));
    if (!base) {
        WARN("cannot get module base; NOT patching");
        return 0;
    }
    // DKUtil 的 detour / write_call_ex 都要跳板；在工作线程里分配，别在 DllMain 持 loader lock 时做。
    dku::Hook::Trampoline::AllocTrampoline(1 << 12);
    if (HeroAura::Hooks::Install(rules, cfg, base)) {
        if (cfg.trayIcons) {
            HeroAura::TrayIcons::Install(rules, base);
        } else {
            INFO("hero tray icons disabled by cfg");
        }
    }
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE a_hModule, DWORD a_ul_reason_for_call, LPVOID)
{
    if (a_ul_reason_for_call == DLL_PROCESS_ATTACH) {
        ::DisableThreadLibraryCalls(a_hModule);
        dku::Logger::Init(Plugin::NAME, std::to_string(Plugin::Version));
        INFO("game type : {}", dku::Hook::GetProcessName(::GetCurrentProcessId()));
        ::CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    }
    return TRUE;
}
