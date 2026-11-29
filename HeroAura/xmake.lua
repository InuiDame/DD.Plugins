includes("../xmake/plugin.lua")

target("hero_aura")
    add_rules("dd.plugin")
    set_version("1.0.0")

    -- 刻意不设 dd.mod，也没有 after_build：构建零副作用，绝不自动写游戏目录。
    -- 安装由用户手动复制 dll + cfg，见 README。
    set_pcxxheader("src/PCH.h")
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
target_end()

-- 离线单测：xmake build hero_aura_test && build/windows/x64/releasedbg/hero_aura_test.exe [Darkest.exe]
target("hero_aura_test")
    set_kind("binary")
    set_default(false)
    set_group("HeroAura/tools")
    set_languages("c++23")
    set_runtimes(is_mode("debug") and "MTd" or "MT")
    set_exceptions("cxx")
    set_warnings("all")
    add_defines("NOMINMAX", "_CRT_SECURE_NO_WARNINGS")
    add_cxflags("/utf-8", "/permissive-", "/Zc:__cplusplus", { tools = "cl" })
    add_includedirs("src")
    set_pcxxheader("tools/TestPCH.h")
    add_files("tools/test_rules.cpp", "src/Rules.cpp")
    add_headerfiles("src/Rules.h", "tools/TestPCH.h")
target_end()
