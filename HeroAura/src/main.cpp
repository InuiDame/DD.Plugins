#include "Config.h"
#include "Hooks.h"
#include "Rules.h"
#include "TrayIcons.h"
#include "Utf8Path.h"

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

// 真正的初始化逻辑。所有 C++ 异常由 WorkThread 的 catch 兜住，
// 硬件异常（AV 等）由同一处的 SEH 兜住，避免异常逃出线程触发 terminate/fastfail。
void RunWorker()
{
    INFO("worker: start");

    // 稍等一下再碰游戏代码：此时 loader lock 已释放，游戏主线程也基本过了启动期。
    ::Sleep(50);

    const auto root = GetGameRoot();
    INFO("worker: game root {}", DdPath::Utf8(root));
    const auto cfgPath = root / "DDModLoader" / "cfg" / "hero_aura.cfg";

    HeroAura::Config::Data cfg;
    // 传宽路径：cfg 目录位于玩家安装路径下，可能含非 ACP 字符。
    if (!HeroAura::Config::Load(cfgPath.wstring(), cfg)) {
        WARN("cannot load/generate cfg, using built-in defaults: {}", DdPath::Utf8(cfgPath));
    }
    if (cfg.debug) dku::Logger::EnableDebug();
    if (!cfg.enabled) {
        INFO("disabled by cfg; no hooks installed");
        return;
    }

    HeroAura::AuraMap rules;
    HeroAura::LoadRules(root.wstring(), rules);
    std::size_t withAura = 0;
    for (const auto& [id, aura] : rules) {
        if (!aura.empty()) ++withAura;
    }
    INFO("hero info scan (startup fallback): {} classes, {} with aura params", rules.size(), withAura);
    // 注意：启动期还没有存档的 mod 列表，字典序兜底扫描可能扫不到光环（或顺序不对）。
    // 即使 withAura==0 也要装 hook：进存档后 detour 会按真实 mod 加载顺序重扫。
    // 没有光环时 detour 里 g_rules.empty() 立即返回，开销可忽略。

    const auto base = reinterpret_cast<std::uintptr_t>(::GetModuleHandleW(nullptr));
    if (!base) {
        WARN("cannot get module base; NOT patching");
        return;
    }
    // 1 个 detour + 2 个 write_call_ex(cave) 都要独立跳板片段；64B 余量太小，
    // 一旦分配不足 DKUtil 的 FATAL 会弹框并 TerminateProcess，表现为启动闪退。
    auto& trampoline = dku::Hook::Trampoline::AllocTrampoline(1 << 12);
    INFO("worker: trampoline capacity={} free={}", trampoline.capacity(), trampoline.free_size());

    if (!HeroAura::Hooks::Install(rules, cfg, base, root.wstring())) {
        WARN("worker: core hooks NOT installed; game left untouched");
        return;
    }
    INFO("worker: core hooks installed");

    if (cfg.trayIcons) {
        HeroAura::TrayIcons::Install(rules, base);
        INFO("worker: tray hook pass finished");
    } else {
        INFO("hero tray icons disabled by cfg");
    }
    INFO("worker: done");
}

// MSVC 不允许同一函数里混用 C++ try/catch 和 SEH __try，分两层：
// 内层只兜 C++ 异常，外层只兜硬件异常，两层都不持有需要展开的 C++ 对象。
DWORD WINAPI WorkerCppGuard(LPVOID)
{
    try {
        RunWorker();
    } catch (const std::exception& e) {
        WARN("worker C++ exception: {}", e.what());
    } catch (...) {
        WARN("worker unknown C++ exception");
    }
    return 0;
}

// DllMain 持着 loader lock，扫目录 / 安装 hook 全部放到工作线程。
DWORD WINAPI Worker(LPVOID)
{
    DWORD sehCode = 0;
    __try {
        WorkerCppGuard(nullptr);
    } __except (sehCode = ::GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
    }
    // 日志调用放到 SEH 块外：异常栈里不要再跑可能分配的 C++ 代码。
    if (sehCode) {
        WARN("worker SEH exception: 0x{:08X}; hooks may be partially installed", sehCode);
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
        INFO("build: hardened (trampoline 4KB, thread exception guard, step logs)");
        ::CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    }
    return TRUE;
}
