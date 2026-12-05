#include "Hooks.h"
#include "Utf8Path.h"

namespace {

bool DirExists(const std::wstring& path)
{
    const DWORD attr = ::GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring ModuleDir(HMODULE module)
{
    wchar_t path[MAX_PATH] = {};
    ::GetModuleFileNameW(module, path, MAX_PATH);
    std::wstring s(path);
    const std::size_t slash = s.find_last_of(L"\\/");
    return slash == std::wstring::npos ? s : s.substr(0, slash + 1);
}

// Darkest.exe 在 <root>\_windows\win64，数据目录在 <root> 下。
std::wstring FindGameRoot(const std::wstring& exeDir)
{
    std::wstring dir = exeDir;
    for (int i = 0; i < 5; ++i) {
        if (DirExists(dir + L"mods") && DirExists(dir + L"heroes")) return dir;
        if (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
        const std::size_t slash = dir.find_last_of(L"\\/");
        if (slash == std::wstring::npos) break;
        dir = dir.substr(0, slash + 1);
    }
    return exeDir;
}

void OnAttach(HMODULE self)
{
    const std::wstring gameRoot = FindGameRoot(ModuleDir(nullptr));
    INFO("HeroLevelCap loading, game root: {}", DdPath::Utf8(std::filesystem::path(gameRoot)));

    HeroLevelCap::CapMap caps;
    HeroLevelCap::LoadRules(gameRoot, caps);
    if (caps.empty()) {
        INFO("no level_cap blocks found; default cap is {}", HeroLevelCap::kDefaultCap);
    }

    // trampoline 分配也移到工作线程：DllMain 里持有 loader lock 时做 VirtualAlloc +
    // 代码补丁 + 递归文件扫描，MOD 多时会长时间霸占 loader lock，与游戏启动期的
    // 资源加载线程（加载 DLL）冲突，表现为"装了很多 MOD + 装本 DLL"才崩。
    // 两个 detour 各需约 25B，64B 余量太小；DKUtil 分配不足会 FATAL + TerminateProcess，
    // 表现为启动闪退。统一放大到 4KB。
    auto& trampoline = dku::Hook::Trampoline::AllocTrampoline(1 << 12);
    INFO("worker: trampoline capacity={} free={}", trampoline.capacity(), trampoline.free_size());

    INFO("worker: installing hooks");
    if (!HeroLevelCap::Hooks::Install(caps)) {
        WARN("worker: hooks NOT installed; game left untouched");
        return;
    }
    INFO("worker: hooks installed");
}

// 工作线程：DllMain 返回后才真正开始跑，此时 loader lock 已释放。
// 只短暂让出，尽早装上补丁（等级是实时算的，晚装不影响最终显示；但越早越稳妥）。
DWORD WINAPI InitWorkerImpl(LPVOID a_param)
{
    ::Sleep(50);
    OnAttach(static_cast<HMODULE>(a_param));
    return 0;
}

// C++ 异常 / 硬件异常都不许逃出线程入口：逃出去就是 std::terminate + fastfail，
// 在 WER 里只留下 Darkest.exe 的 0xC0000409，看不出是哪一步炸的。
// MSVC 不允许同一函数里混用 C++ try/catch 和 SEH __try，分两层。
DWORD WINAPI InitWorkerCppGuard(LPVOID a_param)
{
    try {
        return InitWorkerImpl(a_param);
    } catch (const std::exception& e) {
        WARN("worker C++ exception: {}", e.what());
    } catch (...) {
        WARN("worker unknown C++ exception");
    }
    return 0;
}

DWORD WINAPI InitWorker(LPVOID a_param)
{
    DWORD sehCode = 0;
    __try {
        InitWorkerCppGuard(a_param);
    } __except (sehCode = ::GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
    }
    if (sehCode) {
        WARN("worker SEH exception: 0x{:08X}; hooks may be partially installed", sehCode);
    }
    return 0;
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE a_hModule, DWORD a_reason, LPVOID)
{
    if (a_reason == DLL_PROCESS_ATTACH) {
        // 严格只做不需 loader lock 的最小操作。所有重活（递归扫描 MOD 目录、读 info、
        // 分配 trampoline、打代码补丁）全部交给工作线程，避免长时间持有 loader lock。
        // 另：绝不能在这里等调试器——releasedbg 没定义 NDEBUG 时会卡死 LoadLibraryW。
        dku::Logger::Init(Plugin::NAME, std::to_string(Plugin::Version));
        INFO("game type: {}", dku::Hook::GetProcessName(::GetCurrentProcessId()));
        INFO("build: hardened (trampoline 4KB, thread exception guard, step logs)");

        ::DisableThreadLibraryCalls(a_hModule);
        ::CreateThread(nullptr, 0, InitWorker, a_hModule, 0, nullptr);
    }
    return TRUE;
}
