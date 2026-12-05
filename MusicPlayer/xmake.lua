includes("../xmake/plugin.lua")

-- 游戏侧插件：DDModLoader 加载，默认不部署。
-- 部署条件：DDPath + dd.mod + DD_DEPLOY=1 三者同时成立（见 xmake/plugin.lua）。
target("MusicPlayer")
    add_rules("dd.plugin")
    set_version("0.1.0")
    -- 不写 dd.mod：MVP 阶段不自动部署到任何游戏目录。
    -- 实机验证时由 rig.py 管理的测试目录手动放置 DLL。

    set_pcxxheader("src/PCH.h")
    add_files("src/**.cpp")
    add_headerfiles("src/**.h")
    add_syslinks("ws2_32", "comctl32", "winhttp", "gdi32", "uxtheme")
target_end()

-- 离线单测：不加载 DLL、不碰游戏二进制。
target("musicplayer_test")
    set_kind("binary")
    set_default(false)
    set_group("MusicPlayer/tools")
    set_languages("c++23")
    set_runtimes(is_mode("debug") and "MTd" or "MT")
    add_cxflags("/utf-8", "/permissive-", { tools = "cl" })
    add_files("tools/test_musicplayer.cpp", "src/Config.cpp", "src/PeUtils.cpp", "src/Protocol.cpp")
    add_includedirs("src")
    add_packages("nlohmann_json")
target_end()

-- 离线诊断：用真实 PE 验证 IAT 定位（不启动游戏）
target("pe_probe")
    set_kind("binary")
    set_default(false)
    set_group("MusicPlayer/tools")
    set_languages("c++23")
    set_runtimes(is_mode("debug") and "MTd" or "MT")
    add_cxflags("/utf-8", "/permissive-", { tools = "cl" })
    add_files("tools/pe_probe.cpp", "src/PeUtils.cpp")
    add_includedirs("src")
target_end()
